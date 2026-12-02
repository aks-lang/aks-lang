// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "vm_internal.h"

static void SkipJSONWhitespace(const char **ptr) {
  while (**ptr &&
         (**ptr == ' ' || **ptr == '\t' || **ptr == '\r' || **ptr == '\n')) {
    (*ptr)++;
  }
}

AKSValue ParseJSONVal(const char **ptr, int *Error);

static AKSValue ParseJSONStr(const char **ptr, int *Error) {
  (*ptr)++; // skip opening '"'
  size_t cap = 32;
  size_t len = 0;
  char *buf = malloc(cap);
  while (**ptr && **ptr != '"') {
    char c = **ptr;
    if (c == '\\') {
      (*ptr)++;
      if (!**ptr) {
        *Error = 1;
        break;
      }
      c = **ptr;
      if (c == 'n')
        c = '\n';
      else if (c == 't')
        c = '\t';
      else if (c == 'r')
        c = '\r';
      else if (c == 'b')
        c = '\b';
      else if (c == 'f')
        c = '\f';
      else if (c == '"')
        c = '"';
      else if (c == '\\')
        c = '\\';
      else if (c == '/')
        c = '/';
      else if (c == 'u') {
        uint32_t cp = 0;
        int hex_ok = 1;
        for (int h = 0; h < 4; h++) {
          (*ptr)++;
          char hc = **ptr;
          int val;
          if (hc >= '0' && hc <= '9')
            val = hc - '0';
          else if (hc >= 'a' && hc <= 'f')
            val = hc - 'a' + 10;
          else if (hc >= 'A' && hc <= 'F')
            val = hc - 'A' + 10;
          else {
            hex_ok = 0;
            break;
          }
          cp = (cp << 4) | (uint32_t)val;
        }
        if (!hex_ok) {
          *Error = 1;
          break;
        }
        if (cp <= 0x7F) {
          c = (char)cp;
        } else if (cp <= 0x7FF) {
          if (len + 2 >= cap) {
            cap = cap * 2 + 8;
            buf = realloc(buf, cap);
          }
          buf[len++] = (char)(0xC0 | (cp >> 6));
          buf[len++] = (char)(0x80 | (cp & 0x3F));
          (*ptr)++;
          continue;
        } else {
          if (len + 3 >= cap) {
            cap = cap * 2 + 8;
            buf = realloc(buf, cap);
          }
          buf[len++] = (char)(0xE0 | (cp >> 12));
          buf[len++] = (char)(0x80 | ((cp >> 6) & 0x3F));
          buf[len++] = (char)(0x80 | (cp & 0x3F));
          (*ptr)++;
          continue;
        }
      }
    }
    if (len + 1 >= cap) {
      cap *= 2;
      buf = realloc(buf, cap);
    }
    buf[len++] = c;
    (*ptr)++;
  }
  if (**ptr == '"') {
    (*ptr)++;
  } else {
    *Error = 1;
  }
  buf[len] = '\0';
  AKSValue v = ValStrLen(buf, (int)len);
  free(buf);
  return v;
}

static AKSValue ParseJSONNumber(const char **ptr, int *Error) {
  const char *start = *ptr;
  int isfloat = 0;
  if (**ptr == '-')
    (*ptr)++;
  while (**ptr >= '0' && **ptr <= '9')
    (*ptr)++;
  if (**ptr == '.') {
    isfloat = 1;
    (*ptr)++;
    while (**ptr >= '0' && **ptr <= '9')
      (*ptr)++;
  }
  if (**ptr == 'e' || **ptr == 'E') {
    isfloat = 1;
    (*ptr)++;
    if (**ptr == '+' || **ptr == '-')
      (*ptr)++;
    while (**ptr >= '0' && **ptr <= '9')
      (*ptr)++;
  }
  size_t len = *ptr - start;
  char stackbuf[64];
  char *numbuf = (len < sizeof(stackbuf)) ? stackbuf : malloc(len + 1);
  memcpy(numbuf, start, len);
  numbuf[len] = '\0';
  AKSValue v;
  if (isfloat) {
    v = ValFloat(strtod(numbuf, NULL));
  } else {
    v = ValInt((int64_t)strtoll(numbuf, NULL, 10));
  }
  if (numbuf != stackbuf)
    free(numbuf);
  return v;
}

static AKSValue ParseJSONArr(const char **ptr, int *Error) {
  (*ptr)++; // skip '['
  AKSValue arrval = ValArr(4);
  SkipJSONWhitespace(ptr);
  if (**ptr == ']') {
    (*ptr)++;
    return arrval;
  }
  for (;;) {
    AKSValue item = ParseJSONVal(ptr, Error);
    if (*Error) {
      ValFree(&arrval);
      return ValNull();
    }
    // append item
    AKSArray *a = ValToArr(arrval);
    AksArrayEnsureCapacity(a, a->count + 1);
    a->items[a->count++] = item;

    SkipJSONWhitespace(ptr);
    if (**ptr == ']') {
      (*ptr)++;
      break;
    }
    if (**ptr == ',') {
      (*ptr)++;
    } else {
      *Error = 1;
      ValFree(&arrval);
      return ValNull();
    }
  }
  return arrval;
}

static AKSValue ParseJSONObj(const char **ptr, int *Error) {
  (*ptr)++; // skip '{'
  AKSValue objval = ValStruct("Object");
  SkipJSONWhitespace(ptr);
  if (**ptr == '}') {
    (*ptr)++;
    return objval;
  }
  for (;;) {
    SkipJSONWhitespace(ptr);
    if (**ptr != '"') {
      *Error = 1;
      ValFree(&objval);
      return ValNull();
    }
    AKSValue keyval = ParseJSONStr(ptr, Error);
    if (*Error) {
      ValFree(&objval);
      return ValNull();
    }
    SkipJSONWhitespace(ptr);
    if (**ptr != ':') {
      *Error = 1;
      ValFree(&keyval);
      ValFree(&objval);
      return ValNull();
    }
    (*ptr)++; // skip ':'
    AKSValue val = ParseJSONVal(ptr, Error);
    if (*Error) {
      ValFree(&keyval);
      ValFree(&objval);
      return ValNull();
    }

    // store in object
    AKSStruct *s = ValToObj(objval);
    int found = -1;
    for (int i = 0; i < s->fieldcount; i++) {
      const char *kstr = ValToStrPtr(keyval)->data;
      if (s->fieldnames[i] == kstr || strcmp(s->fieldnames[i], kstr) == 0) {
        found = i;
        break;
      }
    }
    if (found >= 0) {
      ValFree(&s->fieldvals[found]);
      s->fieldvals[found] = val;
    } else {
      s->fieldcount++;
      s->fieldnames = realloc(s->fieldnames, s->fieldcount * sizeof(char *));
      s->fieldvals = realloc(s->fieldvals, s->fieldcount * sizeof(AKSValue));
      s->fieldnames[s->fieldcount - 1] = strdup(ValToStrPtr(keyval)->data);
      s->fieldvals[s->fieldcount - 1] = val;
    }
    ValFree(&keyval);

    SkipJSONWhitespace(ptr);
    if (**ptr == '}') {
      (*ptr)++;
      break;
    }
    if (**ptr == ',') {
      (*ptr)++;
    } else {
      *Error = 1;
      ValFree(&objval);
      return ValNull();
    }
  }
  return objval;
}

AKSValue ParseJSONVal(const char **ptr, int *Error) {
  SkipJSONWhitespace(ptr);
  if (!**ptr) {
    *Error = 1;
    return ValNull();
  }
  if (**ptr == '{') {
    return ParseJSONObj(ptr, Error);
  }
  if (**ptr == '[') {
    return ParseJSONArr(ptr, Error);
  }
  if (**ptr == '"') {
    return ParseJSONStr(ptr, Error);
  }
  if (**ptr == '-' || (**ptr >= '0' && **ptr <= '9')) {
    return ParseJSONNumber(ptr, Error);
  }
  if (strncmp(*ptr, "true", 4) == 0) {
    *ptr += 4;
    return ValBool(1);
  }
  if (strncmp(*ptr, "false", 5) == 0) {
    *ptr += 5;
    return ValBool(0);
  }
  if (strncmp(*ptr, "null", 4) == 0) {
    *ptr += 4;
    return ValNull();
  }
  *Error = 1;
  return ValNull();
}

static void StrIfyString(const char *data, int slen, char **buf, size_t *len,
                         size_t *cap) {
  if (*len + 2 >= *cap) {
    *cap = *cap * 2 + 16;
    *buf = realloc(*buf, *cap);
  }
  (*buf)[(*len)++] = '"';
  for (int i = 0; i < slen; i++) {
    char c = data[i];
    if (c == '"' || c == '\\') {
      if (*len + 2 >= *cap) {
        *cap = *cap * 2 + 16;
        *buf = realloc(*buf, *cap);
      }
      (*buf)[(*len)++] = '\\';
      (*buf)[(*len)++] = c;
    } else if (c == '\n') {
      if (*len + 2 >= *cap) {
        *cap = *cap * 2 + 16;
        *buf = realloc(*buf, *cap);
      }
      (*buf)[(*len)++] = '\\';
      (*buf)[(*len)++] = 'n';
    } else if (c == '\t') {
      if (*len + 2 >= *cap) {
        *cap = *cap * 2 + 16;
        *buf = realloc(*buf, *cap);
      }
      (*buf)[(*len)++] = '\\';
      (*buf)[(*len)++] = 't';
    } else if (c == '\r') {
      if (*len + 2 >= *cap) {
        *cap = *cap * 2 + 16;
        *buf = realloc(*buf, *cap);
      }
      (*buf)[(*len)++] = '\\';
      (*buf)[(*len)++] = 'r';
    } else if (c == '\b') {
      if (*len + 2 >= *cap) {
        *cap = *cap * 2 + 16;
        *buf = realloc(*buf, *cap);
      }
      (*buf)[(*len)++] = '\\';
      (*buf)[(*len)++] = 'b';
    } else if (c == '\f') {
      if (*len + 2 >= *cap) {
        *cap = *cap * 2 + 16;
        *buf = realloc(*buf, *cap);
      }
      (*buf)[(*len)++] = '\\';
      (*buf)[(*len)++] = 'f';
    } else if ((unsigned char)c < 32) {
      if (*len + 6 >= *cap) {
        *cap = *cap * 2 + 16;
        *buf = realloc(*buf, *cap);
      }
      snprintf(*buf + *len, 7, "\\u%04x", (unsigned char)c);
      *len += 6;
    } else {
      if (*len + 1 >= *cap) {
        *cap = *cap * 2 + 16;
        *buf = realloc(*buf, *cap);
      }
      (*buf)[(*len)++] = c;
    }
  }
  if (*len + 1 >= *cap) {
    *cap = *cap * 2 + 16;
    *buf = realloc(*buf, *cap);
  }
  (*buf)[(*len)++] = '"';
}

void StrIfyVal(AKSValue v, char **buf, size_t *len, size_t *cap) {
  char temp[64];
  if (ValKind(v) == VALNULL) {
    const char *s = "null";
    size_t slen = strlen(s);
    if (*len + slen >= *cap) {
      *cap = *cap * 2 + slen;
      *buf = realloc(*buf, *cap);
    }
    memcpy(*buf + *len, s, slen);
    *len += slen;
  } else if (ValKind(v) == VALBOOL) {
    const char *s = ValToBool(v) ? "true" : "false";
    size_t slen = strlen(s);
    if (*len + slen >= *cap) {
      *cap = *cap * 2 + slen;
      *buf = realloc(*buf, *cap);
    }
    memcpy(*buf + *len, s, slen);
    *len += slen;
  } else if (ValKind(v) == VALINT) {
    snprintf(temp, sizeof(temp), "%lld", (long long)ValToInt(v));
    size_t slen = strlen(temp);
    if (*len + slen >= *cap) {
      *cap = *cap * 2 + slen;
      *buf = realloc(*buf, *cap);
    }
    memcpy(*buf + *len, temp, slen);
    *len += slen;
  } else if (ValKind(v) == VALFLOAT) {
    snprintf(temp, sizeof(temp), "%g", ValToFloat(v));
    size_t slen = strlen(temp);
    if (*len + slen >= *cap) {
      *cap = *cap * 2 + slen;
      *buf = realloc(*buf, *cap);
    }
    memcpy(*buf + *len, temp, slen);
    *len += slen;
  } else if (ValKind(v) == VALSTR) {
    StrIfyString(ValToStrPtr(v)->data, ValToStrPtr(v)->len, buf, len, cap);
  } else if (ValKind(v) == VALARR) {
    if (*len + 1 >= *cap) {
      *cap *= 2;
      *buf = realloc(*buf, *cap);
    }
    (*buf)[(*len)++] = '[';
    for (int i = 0; i < ValToArr(v)->count; i++) {
      if (i > 0) {
        if (*len + 1 >= *cap) {
          *cap *= 2;
          *buf = realloc(*buf, *cap);
        }
        (*buf)[(*len)++] = ',';
      }
      StrIfyVal(ValToArr(v)->items[i], buf, len, cap);
    }
    if (*len + 1 >= *cap) {
      *cap *= 2;
      *buf = realloc(*buf, *cap);
    }
    (*buf)[(*len)++] = ']';
  } else if (ValKind(v) == VALTUPLE) {
    if (*len + 1 >= *cap) {
      *cap *= 2;
      *buf = realloc(*buf, *cap);
    }
    (*buf)[(*len)++] = '(';
    for (int i = 0; i < ValToArr(v)->count; i++) {
      if (i > 0) {
        if (*len + 1 >= *cap) {
          *cap *= 2;
          *buf = realloc(*buf, *cap);
        }
        (*buf)[(*len)++] = ',';
      }
      StrIfyVal(ValToArr(v)->items[i], buf, len, cap);
    }
    if (ValToArr(v)->count == 1) {
      if (*len + 1 >= *cap) {
        *cap *= 2;
        *buf = realloc(*buf, *cap);
      }
      (*buf)[(*len)++] = ',';
    }
    if (*len + 1 >= *cap) {
      *cap *= 2;
      *buf = realloc(*buf, *cap);
    }
    (*buf)[(*len)++] = ')';
  } else if (ValKind(v) == VALSTRUCT) {
    if (*len + 1 >= *cap) {
      *cap *= 2;
      *buf = realloc(*buf, *cap);
    }
    (*buf)[(*len)++] = '{';
    for (int i = 0; i < ValToObj(v)->fieldcount; i++) {
      if (i > 0) {
        if (*len + 1 >= *cap) {
          *cap *= 2;
          *buf = realloc(*buf, *cap);
        }
        (*buf)[(*len)++] = ',';
      }
      const char *fn = ValToObj(v)->fieldnames[i];
      StrIfyString(fn, (int)strlen(fn), buf, len, cap);
      if (*len + 1 >= *cap) {
        *cap *= 2;
        *buf = realloc(*buf, *cap);
      }
      (*buf)[(*len)++] = ':';
      StrIfyVal(ValToObj(v)->fieldvals[i], buf, len, cap);
    }
    if (*len + 1 >= *cap) {
      *cap *= 2;
      *buf = realloc(*buf, *cap);
    }
    (*buf)[(*len)++] = '}';
  } else {
    const char *s = "\"[object]\"";
    size_t slen = strlen(s);
    if (*len + slen >= *cap) {
      *cap = *cap * 2 + slen;
      *buf = realloc(*buf, *cap);
    }
    memcpy(*buf + *len, s, slen);
    *len += slen;
  }
}


// Serialization formats helpers CBOR(, messagepack, CSV, TOML, XML, protobuf)

void CBOREncodeVal(AKSValue v, char **buf, size_t *len, size_t *cap) {
#define APPEND_BYTE(b)                                                         \
  do {                                                                         \
    if (*len >= *cap) {                                                        \
      *cap = *cap == 0 ? 256 : *cap * 2;                                       \
      *buf = realloc(*buf, *cap);                                              \
    }                                                                          \
    (*buf)[(*len)++] = (char)(b);                                              \
  } while (0)
#define APPEND_BYTES(bytes, bytes_len)                                         \
  do {                                                                         \
    for (size_t k = 0; k < (size_t)(bytes_len); k++)                           \
      APPEND_BYTE((bytes)[k]);                                                 \
  } while (0)

  ValType t = ValKind(v);
  if (t == VALNULL) {
    APPEND_BYTE(0xF6);
  } else if (t == VALBOOL) {
    APPEND_BYTE(ValToBool(v) ? 0xF5 : 0xF4);
  } else if (t == VALINT) {
    int64_t val = ValToInt(v);
    if (val >= 0) {
      if (val < 24) {
        APPEND_BYTE(val);
      } else if (val < 256) {
        APPEND_BYTE(0x18);
        APPEND_BYTE(val);
      } else if (val < 65536) {
        APPEND_BYTE(0x19);
        APPEND_BYTE((val >> 8) & 255);
        APPEND_BYTE(val & 255);
      } else if (val < 4294967296LL) {
        APPEND_BYTE(0x1a);
        APPEND_BYTE((val >> 24) & 255);
        APPEND_BYTE((val >> 16) & 255);
        APPEND_BYTE((val >> 8) & 255);
        APPEND_BYTE(val & 255);
      } else {
        APPEND_BYTE(0x1b);
        for (int j = 7; j >= 0; j--)
          APPEND_BYTE((val >> (j * 8)) & 255);
      }
    } else {
      int64_t nval = -1 - val;
      if (nval < 24) {
        APPEND_BYTE(0x20 + nval);
      } else if (nval < 256) {
        APPEND_BYTE(0x38);
        APPEND_BYTE(nval);
      } else if (nval < 65536) {
        APPEND_BYTE(0x39);
        APPEND_BYTE((nval >> 8) & 255);
        APPEND_BYTE(nval & 255);
      } else if (nval < 4294967296LL) {
        APPEND_BYTE(0x3a);
        APPEND_BYTE((nval >> 24) & 255);
        APPEND_BYTE((nval >> 16) & 255);
        APPEND_BYTE((nval >> 8) & 255);
        APPEND_BYTE(nval & 255);
      } else {
        APPEND_BYTE(0x3b);
        for (int j = 7; j >= 0; j--)
          APPEND_BYTE((nval >> (j * 8)) & 255);
      }
    }
  } else if (t == VALFLOAT) {
    double val = ValToFloat(v);
    union {
      double d;
      uint8_t b[8];
    } u;
    u.d = val;
    APPEND_BYTE(0xFB);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    APPEND_BYTES(u.b, 8);
#else
    for (int j = 7; j >= 0; j--)
      APPEND_BYTE(u.b[j]);
#endif
  } else if (t == VALSTR) {
    const char *s = ValToStrPtr(v)->data;
    int slen = ValToStrPtr(v)->len;
    if (slen < 24) {
      APPEND_BYTE(0x60 + slen);
    } else if (slen < 256) {
      APPEND_BYTE(0x78);
      APPEND_BYTE(slen);
    } else if (slen < 65536) {
      APPEND_BYTE(0x79);
      APPEND_BYTE((slen >> 8) & 255);
      APPEND_BYTE(slen & 255);
    } else {
      APPEND_BYTE(0x7a);
      APPEND_BYTE((slen >> 24) & 255);
      APPEND_BYTE((slen >> 16) & 255);
      APPEND_BYTE((slen >> 8) & 255);
      APPEND_BYTE(slen & 255);
    }
    APPEND_BYTES(s, slen);
  } else if (t == VALARR || t == VALTUPLE) {
    AKSArray *arr = ValToArr(v);
    int count = arr->count;
    if (count < 24) {
      APPEND_BYTE(0x80 + count);
    } else if (count < 256) {
      APPEND_BYTE(0x98);
      APPEND_BYTE(count);
    } else if (count < 65536) {
      APPEND_BYTE(0x99);
      APPEND_BYTE((count >> 8) & 255);
      APPEND_BYTE(count & 255);
    } else {
      APPEND_BYTE(0x9a);
      APPEND_BYTE((count >> 24) & 255);
      APPEND_BYTE((count >> 16) & 255);
      APPEND_BYTE((count >> 8) & 255);
      APPEND_BYTE(count & 255);
    }
    for (int j = 0; j < count; j++) {
      CBOREncodeVal(arr->items[j], buf, len, cap);
    }
  } else if (t == VALSTRUCT) {
    AKSStruct *s = ValToObj(v);
    int count = s->fieldcount;
    if (count < 24) {
      APPEND_BYTE(0xA0 + count);
    } else if (count < 256) {
      APPEND_BYTE(0xB8);
      APPEND_BYTE(count);
    } else if (count < 65536) {
      APPEND_BYTE(0xB9);
      APPEND_BYTE((count >> 8) & 255);
      APPEND_BYTE(count & 255);
    } else {
      APPEND_BYTE(0xBa);
      APPEND_BYTE((count >> 24) & 255);
      APPEND_BYTE((count >> 16) & 255);
      APPEND_BYTE((count >> 8) & 255);
      APPEND_BYTE(count & 255);
    }
    for (int j = 0; j < count; j++) {
      AKSValue key = ValStr(s->fieldnames[j]);
      CBOREncodeVal(key, buf, len, cap);
      ValFree(&key);
      CBOREncodeVal(s->fieldvals[j], buf, len, cap);
    }
  } else {
    APPEND_BYTE(0xF6);
  }
#undef APPEND_BYTE
#undef APPEND_BYTES
}

AKSValue CBORDecodeVal(const uint8_t **ptr, const uint8_t *end, int *Error) {
  if (*ptr >= end) {
    *Error = 1;
    return ValNull();
  }
  uint8_t b = **ptr;
  (*ptr)++;

  uint8_t major = b >> 5;
  uint8_t info = b & 0x1F;

#define READ_UINT(sz, var)                                                     \
  do {                                                                         \
    if (*ptr + (sz) > end) {                                                   \
      *Error = 1;                                                              \
      return ValNull();                                                        \
    }                                                                          \
    (var) = 0;                                                                 \
    for (int k = 0; k < (sz); k++) {                                           \
      (var) = ((var) << 8) | (*ptr)[k];                                        \
    }                                                                          \
    *ptr += (sz);                                                              \
  } while (0)

  if (major == 0) {
    uint64_t val = info;
    if (info == 24)
      READ_UINT(1, val);
    else if (info == 25)
      READ_UINT(2, val);
    else if (info == 26)
      READ_UINT(4, val);
    else if (info == 27)
      READ_UINT(8, val);
    else if (info > 27) {
      *Error = 1;
      return ValNull();
    }
    return ValInt((int64_t)val);
  } else if (major == 1) {
    uint64_t val = info;
    if (info == 24)
      READ_UINT(1, val);
    else if (info == 25)
      READ_UINT(2, val);
    else if (info == 26)
      READ_UINT(4, val);
    else if (info == 27)
      READ_UINT(8, val);
    else if (info > 27) {
      *Error = 1;
      return ValNull();
    }
    return ValInt(-1 - (int64_t)val);
  } else if (major == 2 || major == 3) {
    uint64_t len = info;
    if (info == 24)
      READ_UINT(1, len);
    else if (info == 25)
      READ_UINT(2, len);
    else if (info == 26)
      READ_UINT(4, len);
    else if (info == 27)
      READ_UINT(8, len);
    else if (info > 27) {
      *Error = 1;
      return ValNull();
    }
    if (*ptr + len > end) {
      *Error = 1;
      return ValNull();
    }
    char *str = malloc(len + 1);
    memcpy(str, *ptr, len);
    str[len] = '\0';
    *ptr += len;
    AKSValue res = ValStrLen(str, (int)len);
    free(str);
    return res;
  } else if (major == 4) {
    uint64_t count = info;
    if (info == 24)
      READ_UINT(1, count);
    else if (info == 25)
      READ_UINT(2, count);
    else if (info == 26)
      READ_UINT(4, count);
    else if (info == 27)
      READ_UINT(8, count);
    else if (info > 27) {
      *Error = 1;
      return ValNull();
    }

    AKSValue res = ValArr((int)count);
    ValToArr(res)->count = (int)count;
    for (uint64_t j = 0; j < count; j++) {
      ValToArr(res)->items[j] = CBORDecodeVal(ptr, end, Error);
      if (*Error) {
        ValFree(&res);
        return ValNull();
      }
    }
    return res;
  } else if (major == 5) {
    uint64_t count = info;
    if (info == 24)
      READ_UINT(1, count);
    else if (info == 25)
      READ_UINT(2, count);
    else if (info == 26)
      READ_UINT(4, count);
    else if (info == 27)
      READ_UINT(8, count);
    else if (info > 27) {
      *Error = 1;
      return ValNull();
    }

    AKSValue res = ValStruct("Object");
    AKSStruct *s = ValToObj(res);
    s->fieldcount = (int)count;
    s->fieldnames = malloc(count * sizeof(char *));
    s->fieldvals = malloc(count * sizeof(AKSValue));
    for (uint64_t j = 0; j < count; j++) {
      AKSValue key = CBORDecodeVal(ptr, end, Error);
      if (*Error || ValKind(key) != VALSTR) {
        ValFree(&key);
        ValFree(&res);
        *Error = 1;
        return ValNull();
      }
      s->fieldnames[j] = strdup(ValToStrPtr(key)->data);
      ValFree(&key);
      s->fieldvals[j] = CBORDecodeVal(ptr, end, Error);
      if (*Error) {
        ValFree(&res);
        return ValNull();
      }
    }
    return res;
  } else if (major == 7) {
    if (info == 20)
      return ValBool(0);
    if (info == 21)
      return ValBool(1);
    if (info == 22)
      return ValNull();
    if (info == 27) {
      union {
        double d;
        uint8_t b[8];
      } u;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
      for (int k = 0; k < 8; k++) {
        if (*ptr >= end) {
          *Error = 1;
          return ValNull();
        }
        u.b[k] = **ptr;
        (*ptr)++;
      }
#else
      for (int k = 7; k >= 0; k--) {
        if (*ptr >= end) {
          *Error = 1;
          return ValNull();
        }
        u.b[k] = **ptr;
        (*ptr)++;
      }
#endif
      return ValFloat(u.d);
    }
  }
  return ValNull();
#undef READ_UINT
}

void MsgpackEncodeVal(AKSValue v, char **buf, size_t *len, size_t *cap) {
#define APPEND_BYTE(b)                                                         \
  do {                                                                         \
    if (*len >= *cap) {                                                        \
      *cap = *cap == 0 ? 256 : *cap * 2;                                       \
      *buf = realloc(*buf, *cap);                                              \
    }                                                                          \
    (*buf)[(*len)++] = (char)(b);                                              \
  } while (0)
#define APPEND_BYTES(bytes, bytes_len)                                         \
  do {                                                                         \
    for (size_t k = 0; k < (size_t)(bytes_len); k++)                           \
      APPEND_BYTE((bytes)[k]);                                                 \
  } while (0)

  ValType t = ValKind(v);
  if (t == VALNULL) {
    APPEND_BYTE(0xC0);
  } else if (t == VALBOOL) {
    APPEND_BYTE(ValToBool(v) ? 0xC3 : 0xC2);
  } else if (t == VALINT) {
    int64_t val = ValToInt(v);
    if (val >= 0) {
      if (val < 128) {
        APPEND_BYTE(val);
      } else if (val < 256) {
        APPEND_BYTE(0xCC);
        APPEND_BYTE(val);
      } else if (val < 65536) {
        APPEND_BYTE(0xCD);
        APPEND_BYTE((val >> 8) & 255);
        APPEND_BYTE(val & 255);
      } else if (val < 4294967296LL) {
        APPEND_BYTE(0xCE);
        APPEND_BYTE((val >> 24) & 255);
        APPEND_BYTE((val >> 16) & 255);
        APPEND_BYTE((val >> 8) & 255);
        APPEND_BYTE(val & 255);
      } else {
        APPEND_BYTE(0xCF);
        for (int j = 7; j >= 0; j--)
          APPEND_BYTE((val >> (j * 8)) & 255);
      }
    } else {
      if (val >= -32) {
        APPEND_BYTE(0xE0 | (val & 0x1F));
      } else if (val >= -128) {
        APPEND_BYTE(0xD0);
        APPEND_BYTE(val & 255);
      } else if (val >= -32768) {
        APPEND_BYTE(0xD1);
        APPEND_BYTE((val >> 8) & 255);
        APPEND_BYTE(val & 255);
      } else if (val >= -2147483648LL) {
        APPEND_BYTE(0xD2);
        APPEND_BYTE((val >> 24) & 255);
        APPEND_BYTE((val >> 16) & 255);
        APPEND_BYTE((val >> 8) & 255);
        APPEND_BYTE(val & 255);
      } else {
        APPEND_BYTE(0xD3);
        for (int j = 7; j >= 0; j--)
          APPEND_BYTE((val >> (j * 8)) & 255);
      }
    }
  } else if (t == VALFLOAT) {
    double val = ValToFloat(v);
    union {
      double d;
      uint8_t b[8];
    } u;
    u.d = val;
    APPEND_BYTE(0xCB);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    APPEND_BYTES(u.b, 8);
#else
    for (int j = 7; j >= 0; j--)
      APPEND_BYTE(u.b[j]);
#endif
  } else if (t == VALSTR) {
    const char *s = ValToStrPtr(v)->data;
    int slen = ValToStrPtr(v)->len;
    if (slen < 32) {
      APPEND_BYTE(0xA0 + slen);
    } else if (slen < 256) {
      APPEND_BYTE(0xD9);
      APPEND_BYTE(slen);
    } else if (slen < 65536) {
      APPEND_BYTE(0xDA);
      APPEND_BYTE((slen >> 8) & 255);
      APPEND_BYTE(slen & 255);
    } else {
      APPEND_BYTE(0xDB);
      APPEND_BYTE((slen >> 24) & 255);
      APPEND_BYTE((slen >> 16) & 255);
      APPEND_BYTE((slen >> 8) & 255);
      APPEND_BYTE(slen & 255);
    }
    APPEND_BYTES(s, slen);
  } else if (t == VALARR || t == VALTUPLE) {
    AKSArray *arr = ValToArr(v);
    int count = arr->count;
    if (count < 16) {
      APPEND_BYTE(0x90 + count);
    } else if (count < 65536) {
      APPEND_BYTE(0xDC);
      APPEND_BYTE((count >> 8) & 255);
      APPEND_BYTE(count & 255);
    } else {
      APPEND_BYTE(0xDD);
      APPEND_BYTE((count >> 24) & 255);
      APPEND_BYTE((count >> 16) & 255);
      APPEND_BYTE((count >> 8) & 255);
      APPEND_BYTE(count & 255);
    }
    for (int j = 0; j < count; j++) {
      MsgpackEncodeVal(arr->items[j], buf, len, cap);
    }
  } else if (t == VALSTRUCT) {
    AKSStruct *s = ValToObj(v);
    int count = s->fieldcount;
    if (count < 16) {
      APPEND_BYTE(0x80 + count);
    } else if (count < 65536) {
      APPEND_BYTE(0xDE);
      APPEND_BYTE((count >> 8) & 255);
      APPEND_BYTE(count & 255);
    } else {
      APPEND_BYTE(0xDF);
      APPEND_BYTE((count >> 24) & 255);
      APPEND_BYTE((count >> 16) & 255);
      APPEND_BYTE((count >> 8) & 255);
      APPEND_BYTE(count & 255);
    }
    for (int j = 0; j < count; j++) {
      AKSValue key = ValStr(s->fieldnames[j]);
      MsgpackEncodeVal(key, buf, len, cap);
      ValFree(&key);
      MsgpackEncodeVal(s->fieldvals[j], buf, len, cap);
    }
  } else {
    APPEND_BYTE(0xC0);
  }
#undef APPEND_BYTE
#undef APPEND_BYTES
}

AKSValue MsgpackDecodeVal(const uint8_t **ptr, const uint8_t *end, int *Error) {
  if (*ptr >= end) {
    *Error = 1;
    return ValNull();
  }
  uint8_t b = **ptr;
  (*ptr)++;

#define READ_UINT(sz, var)                                                     \
  do {                                                                         \
    if (*ptr + (sz) > end) {                                                   \
      *Error = 1;                                                              \
      return ValNull();                                                        \
    }                                                                          \
    (var) = 0;                                                                 \
    for (int k = 0; k < (sz); k++) {                                           \
      (var) = ((var) << 8) | (*ptr)[k];                                        \
    }                                                                          \
    *ptr += (sz);                                                              \
  } while (0)

  if (b <= 0x7F) {
    return ValInt(b);
  } else if (b >= 0x80 && b <= 0x8F) {
    int count = b & 0x0F;
    AKSValue res = ValStruct("Object");
    AKSStruct *s = ValToObj(res);
    s->fieldcount = count;
    s->fieldnames = malloc(count * sizeof(char *));
    s->fieldvals = malloc(count * sizeof(AKSValue));
    for (int j = 0; j < count; j++) {
      AKSValue key = MsgpackDecodeVal(ptr, end, Error);
      if (*Error || ValKind(key) != VALSTR) {
        ValFree(&key);
        ValFree(&res);
        *Error = 1;
        return ValNull();
      }
      s->fieldnames[j] = strdup(ValToStrPtr(key)->data);
      ValFree(&key);
      s->fieldvals[j] = MsgpackDecodeVal(ptr, end, Error);
      if (*Error) {
        ValFree(&res);
        return ValNull();
      }
    }
    return res;
  } else if (b >= 0x90 && b <= 0x9F) {
    int count = b & 0x0F;
    AKSValue res = ValArr(count);
    ValToArr(res)->count = count;
    for (int j = 0; j < count; j++) {
      ValToArr(res)->items[j] = MsgpackDecodeVal(ptr, end, Error);
      if (*Error) {
        ValFree(&res);
        return ValNull();
      }
    }
    return res;
  } else if (b >= 0xA0 && b <= 0xBF) {
    int len = b & 0x1F;
    if (*ptr + len > end) {
      *Error = 1;
      return ValNull();
    }
    char *str = malloc(len + 1);
    memcpy(str, *ptr, len);
    str[len] = '\0';
    *ptr += len;
    AKSValue res = ValStrLen(str, len);
    free(str);
    return res;
  } else if (b == 0xC0) {
    return ValNull();
  } else if (b == 0xC2) {
    return ValBool(0);
  } else if (b == 0xC3) {
    return ValBool(1);
  } else if (b == 0xCB) {
    union {
      double d;
      uint8_t b[8];
    } u;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    for (int k = 0; k < 8; k++) {
      if (*ptr >= end) {
        *Error = 1;
        return ValNull();
      }
      u.b[k] = **ptr;
      (*ptr)++;
    }
#else
    for (int k = 7; k >= 0; k--) {
      if (*ptr >= end) {
        *Error = 1;
        return ValNull();
      }
      u.b[k] = **ptr;
      (*ptr)++;
    }
#endif
    return ValFloat(u.d);
  } else if (b == 0xCC) {
    uint64_t val;
    READ_UINT(1, val);
    return ValInt((int64_t)val);
  } else if (b == 0xCD) {
    uint64_t val;
    READ_UINT(2, val);
    return ValInt((int64_t)val);
  } else if (b == 0xCE) {
    uint64_t val;
    READ_UINT(4, val);
    return ValInt((int64_t)val);
  } else if (b == 0xCF) {
    uint64_t val;
    READ_UINT(8, val);
    return ValInt((int64_t)val);
  } else if (b == 0xD0) {
    int64_t val;
    if (*ptr + 1 > end) {
      *Error = 1;
      return ValNull();
    }
    val = (int8_t)**ptr;
    (*ptr)++;
    return ValInt(val);
  } else if (b == 0xD1) {
    int64_t val;
    if (*ptr + 2 > end) {
      *Error = 1;
      return ValNull();
    }
    val = (int16_t)(((*ptr)[0] << 8) | (*ptr)[1]);
    *ptr += 2;
    return ValInt(val);
  } else if (b == 0xD2) {
    int64_t val;
    if (*ptr + 4 > end) {
      *Error = 1;
      return ValNull();
    }
    val = (int32_t)(((*ptr)[0] << 24) | ((*ptr)[1] << 16) | ((*ptr)[2] << 8) |
                    (*ptr)[3]);
    *ptr += 4;
    return ValInt(val);
  } else if (b == 0xD3) {
    uint64_t val;
    READ_UINT(8, val);
    return ValInt((int64_t)val);
  } else if (b == 0xD9) {
    uint64_t len;
    READ_UINT(1, len);
    if (*ptr + len > end) {
      *Error = 1;
      return ValNull();
    }
    char *str = malloc(len + 1);
    memcpy(str, *ptr, len);
    str[len] = '\0';
    *ptr += len;
    AKSValue res = ValStrLen(str, (int)len);
    free(str);
    return res;
  } else if (b == 0xDA) {
    uint64_t len;
    READ_UINT(2, len);
    if (*ptr + len > end) {
      *Error = 1;
      return ValNull();
    }
    char *str = malloc(len + 1);
    memcpy(str, *ptr, len);
    str[len] = '\0';
    *ptr += len;
    AKSValue res = ValStrLen(str, (int)len);
    free(str);
    return res;
  } else if (b == 0xDB) {
    uint64_t len;
    READ_UINT(4, len);
    if (*ptr + len > end) {
      *Error = 1;
      return ValNull();
    }
    char *str = malloc(len + 1);
    memcpy(str, *ptr, len);
    str[len] = '\0';
    *ptr += len;
    AKSValue res = ValStrLen(str, (int)len);
    free(str);
    return res;
  } else if (b == 0xDC) {
    uint64_t count;
    READ_UINT(2, count);
    AKSValue res = ValArr((int)count);
    ValToArr(res)->count = (int)count;
    for (uint64_t j = 0; j < count; j++) {
      ValToArr(res)->items[j] = MsgpackDecodeVal(ptr, end, Error);
      if (*Error) {
        ValFree(&res);
        return ValNull();
      }
    }
    return res;
  } else if (b == 0xDD) {
    uint64_t count;
    READ_UINT(4, count);
    AKSValue res = ValArr((int)count);
    ValToArr(res)->count = (int)count;
    for (uint64_t j = 0; j < count; j++) {
      ValToArr(res)->items[j] = MsgpackDecodeVal(ptr, end, Error);
      if (*Error) {
        ValFree(&res);
        return ValNull();
      }
    }
    return res;
  } else if (b == 0xDE) {
    uint64_t count;
    READ_UINT(2, count);
    AKSValue res = ValStruct("Object");
    AKSStruct *s = ValToObj(res);
    s->fieldcount = (int)count;
    s->fieldnames = malloc(count * sizeof(char *));
    s->fieldvals = malloc(count * sizeof(AKSValue));
    for (uint64_t j = 0; j < count; j++) {
      AKSValue key = MsgpackDecodeVal(ptr, end, Error);
      if (*Error || ValKind(key) != VALSTR) {
        ValFree(&key);
        ValFree(&res);
        *Error = 1;
        return ValNull();
      }
      s->fieldnames[j] = strdup(ValToStrPtr(key)->data);
      ValFree(&key);
      s->fieldvals[j] = MsgpackDecodeVal(ptr, end, Error);
      if (*Error) {
        ValFree(&res);
        return ValNull();
      }
    }
    return res;
  } else if (b == 0xDF) {
    uint64_t count;
    READ_UINT(4, count);
    AKSValue res = ValStruct("Object");
    AKSStruct *s = ValToObj(res);
    s->fieldcount = (int)count;
    s->fieldnames = malloc(count * sizeof(char *));
    s->fieldvals = malloc(count * sizeof(AKSValue));
    for (uint64_t j = 0; j < count; j++) {
      AKSValue key = MsgpackDecodeVal(ptr, end, Error);
      if (*Error || ValKind(key) != VALSTR) {
        ValFree(&key);
        ValFree(&res);
        *Error = 1;
        return ValNull();
      }
      s->fieldnames[j] = strdup(ValToStrPtr(key)->data);
      ValFree(&key);
      s->fieldvals[j] = MsgpackDecodeVal(ptr, end, Error);
      if (*Error) {
        ValFree(&res);
        return ValNull();
      }
    }
    return res;
  } else if (b >= 0xE0) {
    return ValInt((int8_t)b);
  }
  return ValNull();
#undef READ_UINT
}

AKSValue ParseCSVStr(const char *csv) {
  AKSValue res = ValArr(0);
  AKSArray *res_arr = ValToArr(res);
  AKSValue headers = ValNull();
  const char *p = csv;
  int len = (int)strlen(csv);
  char *cell = malloc(len + 1);
  int clen = 0;
  AKSValue current_row = ValArr(0);
  int in_quotes = 0;

  for (int i = 0; i <= len; i++) {
    char c = (i == len) ? '\n' : p[i];
    if (i == len && clen == 0 && ValToArr(current_row)->count == 0)
      break;
    if (in_quotes) {
      if (c == '"') {
        if (i + 1 < len && p[i + 1] == '"') {
          cell[clen++] = '"';
          i++;
        } else {
          in_quotes = 0;
        }
      } else {
        cell[clen++] = c;
      }
    } else {
      if (c == '"') {
        in_quotes = 1;
      } else if (c == ',') {
        cell[clen] = '\0';
        AKSValue cv = ValStrLen(cell, clen);
        clen = 0;
        AKSArray *cr = ValToArr(current_row);
        if (cr->count >= cr->capacity) {
          cr->capacity = cr->capacity == 0 ? 4 : cr->capacity * 2;
          cr->items = realloc(cr->items, cr->capacity * sizeof(AKSValue));
        }
        cr->items[cr->count++] = cv;
      } else if (c == '\n' || c == '\r') {
        if (c == '\r' && i + 1 < len && p[i + 1] == '\n')
          i++;
        cell[clen] = '\0';
        AKSValue cv = ValStrLen(cell, clen);
        clen = 0;
        AKSArray *cr = ValToArr(current_row);
        if (cr->count >= cr->capacity) {
          cr->capacity = cr->capacity == 0 ? 4 : cr->capacity * 2;
          cr->items = realloc(cr->items, cr->capacity * sizeof(AKSValue));
        }
        cr->items[cr->count++] = cv;

        if (ValKind(headers) == VALNULL) {
          headers = current_row;
        } else {
          AKSValue obj = ValStruct("Object");
          AKSStruct *s = ValToObj(obj);
          AKSArray *hdr_arr = ValToArr(headers);
          AKSArray *row_arr = ValToArr(current_row);
          int count = hdr_arr->count;
          s->fieldcount = count;
          s->fieldnames = malloc(count * sizeof(char *));
          s->fieldvals = malloc(count * sizeof(AKSValue));
          for (int k = 0; k < count; k++) {
            s->fieldnames[k] = strdup(ValToStrPtr(hdr_arr->items[k])->data);
            if (k < row_arr->count) {
              s->fieldvals[k] = ValCopy(row_arr->items[k]);
            } else {
              s->fieldvals[k] = ValNull();
            }
          }
          if (res_arr->count >= res_arr->capacity) {
            res_arr->capacity =
                res_arr->capacity == 0 ? 4 : res_arr->capacity * 2;
            res_arr->items =
                realloc(res_arr->items, res_arr->capacity * sizeof(AKSValue));
          }
          res_arr->items[res_arr->count++] = obj;
          ValFree(&current_row);
        }
        current_row = ValArr(0);
      } else {
        cell[clen++] = c;
      }
    }
  }
  free(cell);
  ValFree(&headers);
  ValFree(&current_row);
  return res;
}

static void CSVAppendEscaped(const char *s, char **buf, size_t *len,
                             size_t *cap) {
#define APPEND_BYTE(b)                                                         \
  do {                                                                         \
    if (*len >= *cap) {                                                        \
      *cap = *cap == 0 ? 256 : *cap * 2;                                       \
      *buf = realloc(*buf, *cap);                                              \
    }                                                                          \
    (*buf)[(*len)++] = (char)(b);                                              \
  } while (0)

  int needs_quotes = 0;
  for (int i = 0; s[i] != '\0'; i++) {
    if (s[i] == ',' || s[i] == '"' || s[i] == '\n' || s[i] == '\r') {
      needs_quotes = 1;
      break;
    }
  }
  if (needs_quotes) {
    APPEND_BYTE('"');
    for (int i = 0; s[i] != '\0'; i++) {
      if (s[i] == '"') {
        APPEND_BYTE('"');
        APPEND_BYTE('"');
      } else {
        APPEND_BYTE(s[i]);
      }
    }
    APPEND_BYTE('"');
  } else {
    for (int i = 0; s[i] != '\0'; i++) {
      APPEND_BYTE(s[i]);
    }
  }
#undef APPEND_BYTE
}

char *StringifyCSV(AKSValue arr) {
  size_t cap = 256;
  size_t len = 0;
  char *buf = malloc(cap);
#define APPEND_BYTE(b)                                                         \
  do {                                                                         \
    if (len >= cap) {                                                          \
      cap = cap == 0 ? 256 : cap * 2;                                          \
      buf = realloc(buf, cap);                                                 \
    }                                                                          \
    buf[len++] = (char)(b);                                                    \
  } while (0)

  if (ValKind(arr) != VALARR || ValToArr(arr)->count == 0) {
    APPEND_BYTE('\0');
    return buf;
  }
  AKSArray *a = ValToArr(arr);
  int hcap = 8, hcount = 0;
  char **headers = malloc(hcap * sizeof(char *));
  for (int i = 0; i < a->count; i++) {
    if (ValKind(a->items[i]) == VALSTRUCT) {
      AKSStruct *s = ValToObj(a->items[i]);
      for (int j = 0; j < s->fieldcount; j++) {
        if (s->fieldnames[j][0] == '$')
          continue;
        int found = 0;
        for (int k = 0; k < hcount; k++) {
          if (strcmp(headers[k], s->fieldnames[j]) == 0) {
            found = 1;
            break;
          }
        }
        if (!found) {
          if (hcount >= hcap) {
            hcap *= 2;
            headers = realloc(headers, hcap * sizeof(char *));
          }
          headers[hcount++] = s->fieldnames[j];
        }
      }
    }
  }
  if (hcount > 0) {
    for (int i = 0; i < hcount; i++) {
      if (i > 0)
        APPEND_BYTE(',');
      CSVAppendEscaped(headers[i], &buf, &len, &cap);
    }
    APPEND_BYTE('\n');
    for (int i = 0; i < a->count; i++) {
      if (ValKind(a->items[i]) == VALSTRUCT) {
        AKSStruct *s = ValToObj(a->items[i]);
        for (int j = 0; j < hcount; j++) {
          if (j > 0)
            APPEND_BYTE(',');
          int foundidx = -1;
          for (int k = 0; k < s->fieldcount; k++) {
            if (strcmp(s->fieldnames[k], headers[j]) == 0) {
              foundidx = k;
              break;
            }
          }
          if (foundidx >= 0) {
            AKSValue v = s->fieldvals[foundidx];
            if (ValKind(v) == VALSTR) {
              CSVAppendEscaped(ValToStrPtr(v)->data, &buf, &len, &cap);
            } else if (ValKind(v) != VALNULL) {
              AKSValue temp_str = ValToStr(v);
              CSVAppendEscaped(ValToStrPtr(temp_str)->data, &buf, &len, &cap);
              ValFree(&temp_str);
            }
          }
        }
        APPEND_BYTE('\n');
      }
    }
  }
  free(headers);
  APPEND_BYTE('\0');
  return buf;
#undef APPEND_BYTE
}

static const char *TrimSpaces(const char *s) {
  while (*s == ' ' || *s == '\t')
    s++;
  return s;
}

static AKSValue ParseTOMLVal(const char *ValStr) {
  ValStr = TrimSpaces(ValStr);
  int len = (int)strlen(ValStr);
  while (len > 0 && (ValStr[len - 1] == ' ' || ValStr[len - 1] == '\t' ||
                     ValStr[len - 1] == '\r' || ValStr[len - 1] == '\n'))
    len--;
  if (len >= 2 && ValStr[0] == '"' && ValStr[len - 1] == '"') {
    char *str = malloc(len - 1);
    memcpy(str, ValStr + 1, len - 2);
    str[len - 2] = '\0';
    AKSValue res = ValStrLen(str, len - 2);
    free(str);
    return res;
  }
  if (strncmp(ValStr, "true", 4) == 0)
    return ValBool(1);
  if (strncmp(ValStr, "false", 5) == 0)
    return ValBool(0);
  char *endptr;
  int64_t iv = strtoll(ValStr, &endptr, 10);
  if (endptr == ValStr + len)
    return ValInt(iv);
  double fv = strtod(ValStr, &endptr);
  if (endptr == ValStr + len)
    return ValFloat(fv);
  char *str = malloc(len + 1);
  memcpy(str, ValStr, len);
  str[len] = '\0';
  AKSValue res = ValStrLen(str, len);
  free(str);
  return res;
}

AKSValue ParseTOMLStr(const char *toml) {
  AKSValue res = ValStruct("Object");
  AKSStruct *root = ValToObj(res);
  AKSStruct *current_table = root;
  const char *p = toml;
  char line[512];

  while (*p) {
    int lidx = 0;
    while (*p && *p != '\n' && *p != '\r' && lidx < 511) {
      line[lidx++] = *p++;
    }
    line[lidx] = '\0';
    if (*p == '\r')
      p++;
    if (*p == '\n')
      p++;
    const char *tline = TrimSpaces(line);
    if (tline[0] == '\0' || tline[0] == '#')
      continue;
    int len = (int)strlen(tline);
    if (tline[0] == '[' && tline[len - 1] == ']') {
      char tablename[256];
      int tlen = len - 2;
      if (tlen > 255)
        tlen = 255;
      memcpy(tablename, tline + 1, tlen);
      tablename[tlen] = '\0';
      AKSValue tableval = ValStruct("Object");
      root->fieldnames =
          realloc(root->fieldnames, (root->fieldcount + 1) * sizeof(char *));
      root->fieldvals =
          realloc(root->fieldvals, (root->fieldcount + 1) * sizeof(AKSValue));
      root->fieldnames[root->fieldcount] = strdup(tablename);
      root->fieldvals[root->fieldcount] = tableval;
      root->fieldcount++;
      current_table = ValToObj(tableval);
    } else {
      const char *eq = strchr(tline, '=');
      if (eq) {
        char key[256];
        int klen = (int)(eq - tline);
        while (klen > 0 && (tline[klen - 1] == ' ' || tline[klen - 1] == '\t'))
          klen--;
        if (klen > 255)
          klen = 255;
        memcpy(key, tline, klen);
        key[klen] = '\0';
        AKSValue val = ParseTOMLVal(eq + 1);
        current_table->fieldnames =
            realloc(current_table->fieldnames,
                    (current_table->fieldcount + 1) * sizeof(char *));
        current_table->fieldvals =
            realloc(current_table->fieldvals,
                    (current_table->fieldcount + 1) * sizeof(AKSValue));
        current_table->fieldnames[current_table->fieldcount] = strdup(key);
        current_table->fieldvals[current_table->fieldcount] = val;
        current_table->fieldcount++;
      }
    }
  }
  return res;
}

static void TOMLStringifyTable(AKSStruct *s, const char *prefix, char **buf,
                               size_t *len, size_t *cap) {
#define APPEND_BYTE(b)                                                         \
  do {                                                                         \
    if (*len >= *cap) {                                                        \
      *cap = *cap == 0 ? 256 : *cap * 2;                                       \
      *buf = realloc(*buf, *cap);                                              \
    }                                                                          \
    (*buf)[(*len)++] = (char)(b);                                              \
  } while (0)
#define APPEND_STR(str)                                                        \
  do {                                                                         \
    for (int k = 0; (str)[k] != '\0'; k++)                                     \
      APPEND_BYTE((str)[k]);                                                   \
  } while (0)

  for (int i = 0; i < s->fieldcount; i++) {
    if (s->fieldnames[i][0] == '$')
      continue;
    ValType t = ValKind(s->fieldvals[i]);
    if (t != VALSTRUCT && t != VALARR) {
      APPEND_STR(s->fieldnames[i]);
      APPEND_STR(" = ");
      if (t == VALSTR) {
        APPEND_BYTE('"');
        APPEND_STR(ValToStrPtr(s->fieldvals[i])->data);
        APPEND_BYTE('"');
      } else {
        AKSValue temp_str = ValToStr(s->fieldvals[i]);
        APPEND_STR(ValToStrPtr(temp_str)->data);
        ValFree(&temp_str);
      }
      APPEND_BYTE('\n');
    }
  }
  for (int i = 0; i < s->fieldcount; i++) {
    if (s->fieldnames[i][0] == '$')
      continue;
    ValType t = ValKind(s->fieldvals[i]);
    if (t == VALSTRUCT) {
      APPEND_BYTE('\n');
      APPEND_BYTE('[');
      if (prefix && prefix[0] != '\0') {
        APPEND_STR(prefix);
        APPEND_BYTE('.');
      }
      APPEND_STR(s->fieldnames[i]);
      APPEND_BYTE(']');
      APPEND_BYTE('\n');
      char newprefix[512];
      if (prefix && prefix[0] != '\0') {
        snprintf(newprefix, sizeof(newprefix), "%s.%s", prefix,
                 s->fieldnames[i]);
      } else {
        snprintf(newprefix, sizeof(newprefix), "%s", s->fieldnames[i]);
      }
      TOMLStringifyTable(ValToObj(s->fieldvals[i]), newprefix, buf, len, cap);
    }
  }
#undef APPEND_BYTE
#undef APPEND_STR
}

char *StringifyTOML(AKSValue val) {
  size_t cap = 256;
  size_t len = 0;
  char *buf = malloc(cap);
  buf[0] = '\0';
  if (ValKind(val) == VALSTRUCT) {
    TOMLStringifyTable(ValToObj(val), "", &buf, &len, &cap);
  }
  if (len >= cap) {
    cap += 1;
    buf = realloc(buf, cap);
  }
  buf[len] = '\0';
  return buf;
}

AKSValue ParseXMLStr(const char *xml) {
  AKSValue res = ValStruct("Object");
  AKSStruct *current = ValToObj(res);
  const char *p = xml;
  while (*p) {
    p = strchr(p, '<');
    if (!p)
      break;
    p++;
    if (*p == '/') {
      p = strchr(p, '>');
      if (p)
        p++;
      continue;
    }
    if (*p == '!' || *p == '?') {
      p = strchr(p, '>');
      if (p)
        p++;
      continue;
    }
    char tag[256];
    int tidx = 0;
    while (*p && *p != '>' && *p != '/' && *p != ' ' && tidx < 255) {
      tag[tidx++] = *p++;
    }
    tag[tidx] = '\0';
    while (*p && *p != '>' && *p != '/')
      p++;
    int self_closing = 0;
    if (*p == '/') {
      self_closing = 1;
      p++;
    }
    if (*p == '>')
      p++;
    if (self_closing) {
      current->fieldnames = realloc(current->fieldnames,
                                    (current->fieldcount + 1) * sizeof(char *));
      current->fieldvals = realloc(
          current->fieldvals, (current->fieldcount + 1) * sizeof(AKSValue));
      current->fieldnames[current->fieldcount] = strdup(tag);
      current->fieldvals[current->fieldcount] = ValNull();
      current->fieldcount++;
      continue;
    }
    const char *next_tag = strchr(p, '<');
    if (next_tag) {
      int is_child = (next_tag[1] != '/');
      if (is_child) {
        AKSValue child = ParseXMLStr(p);
        current->fieldnames = realloc(
            current->fieldnames, (current->fieldcount + 1) * sizeof(char *));
        current->fieldvals = realloc(
            current->fieldvals, (current->fieldcount + 1) * sizeof(AKSValue));
        current->fieldnames[current->fieldcount] = strdup(tag);
        current->fieldvals[current->fieldcount] = child;
        current->fieldcount++;
        p = next_tag;
      } else {
        int clen = (int)(next_tag - p);
        char *content = malloc(clen + 1);
        memcpy(content, p, clen);
        content[clen] = '\0';
        AKSValue val = ValStrLen(content, clen);
        free(content);
        current->fieldnames = realloc(
            current->fieldnames, (current->fieldcount + 1) * sizeof(char *));
        current->fieldvals = realloc(
            current->fieldvals, (current->fieldcount + 1) * sizeof(AKSValue));
        current->fieldnames[current->fieldcount] = strdup(tag);
        current->fieldvals[current->fieldcount] = val;
        current->fieldcount++;
        p = next_tag;
      }
    }
  }
  return res;
}

static void XMLStringifyVal(const char *name, AKSValue v, char **buf,
                            size_t *len, size_t *cap) {
#define APPEND_BYTE(b)                                                         \
  do {                                                                         \
    if (*len >= *cap) {                                                        \
      *cap = *cap == 0 ? 256 : *cap * 2;                                       \
      *buf = realloc(*buf, *cap);                                              \
    }                                                                          \
    (*buf)[(*len)++] = (char)(b);                                              \
  } while (0)
#define APPEND_STR(str)                                                        \
  do {                                                                         \
    for (int k = 0; (str)[k] != '\0'; k++)                                     \
      APPEND_BYTE((str)[k]);                                                   \
  } while (0)

  APPEND_BYTE('<');
  APPEND_STR(name);
  APPEND_BYTE('>');
  ValType t = ValKind(v);
  if (t == VALSTRUCT) {
    AKSStruct *s = ValToObj(v);
    for (int i = 0; i < s->fieldcount; i++) {
      if (s->fieldnames[i][0] == '$')
        continue;
      XMLStringifyVal(s->fieldnames[i], s->fieldvals[i], buf, len, cap);
    }
  } else {
    AKSValue temp_str = ValToStr(v);
    APPEND_STR(ValToStrPtr(temp_str)->data);
    ValFree(&temp_str);
  }
  APPEND_STR("</");
  APPEND_STR(name);
  APPEND_BYTE('>');
#undef APPEND_BYTE
#undef APPEND_STR
}

char *StringifyXML(AKSValue val) {
  size_t cap = 256;
  size_t len = 0;
  char *buf = malloc(cap);
  buf[0] = '\0';
  if (ValKind(val) == VALSTRUCT) {
    AKSStruct *s = ValToObj(val);
    XMLStringifyVal(s->typename, val, &buf, &len, &cap);
  } else {
    XMLStringifyVal("root", val, &buf, &len, &cap);
  }
  if (len >= cap) {
    cap += 1;
    buf = realloc(buf, cap);
  }
  buf[len] = '\0';
  return buf;
}

static void WriteProtoVarint(uint64_t val, char **buf, size_t *len,
                             size_t *cap) {
#define APPEND_BYTE(b)                                                         \
  do {                                                                         \
    if (*len >= *cap) {                                                        \
      *cap = *cap == 0 ? 256 : *cap * 2;                                       \
      *buf = realloc(*buf, *cap);                                              \
    }                                                                          \
    (*buf)[(*len)++] = (char)(b);                                              \
  } while (0)
  while (val >= 128) {
    APPEND_BYTE((val & 127) | 128);
    val >>= 7;
  }
  APPEND_BYTE(val);
#undef APPEND_BYTE
}

static uint64_t ReadProtoVarint(const uint8_t **ptr, const uint8_t *end,
                                int *Error) {
  uint64_t val = 0;
  int shift = 0;
  while (1) {
    if (*ptr >= end) {
      *Error = 1;
      return 0;
    }
    uint8_t b = **ptr;
    (*ptr)++;
    val |= ((uint64_t)(b & 127) << shift);
    if ((b & 128) == 0)
      break;
    shift += 7;
  }
  return val;
}

char *ProtobufEncodeObjFunc(AKSValue obj, AKSValue mapping, size_t *out_len) {
  size_t cap = 256;
  size_t len = 0;
  char *buf = malloc(cap);
#define APPEND_BYTE(b)                                                         \
  do {                                                                         \
    if (len >= cap) {                                                          \
      cap = cap == 0 ? 256 : cap * 2;                                          \
      buf = realloc(buf, cap);                                                 \
    }                                                                          \
    buf[len++] = (char)(b);                                                    \
  } while (0)
#define APPEND_BYTES(bytes, bytes_len)                                         \
  do {                                                                         \
    for (size_t k = 0; k < (size_t)(bytes_len); k++)                           \
      APPEND_BYTE((bytes)[k]);                                                 \
  } while (0)

  if (ValKind(obj) != VALSTRUCT || ValKind(mapping) != VALSTRUCT) {
    *out_len = 0;
    return buf;
  }
  AKSStruct *o = ValToObj(obj);
  AKSStruct *m = ValToObj(mapping);
  for (int i = 0; i < m->fieldcount; i++) {
    int field_num = atoi(m->fieldnames[i]);
    if (field_num <= 0)
      continue;
    const char *fieldname = ValToStrPtr(m->fieldvals[i])->data;
    int fidx = -1;
    for (int k = 0; k < o->fieldcount; k++) {
      if (strcmp(o->fieldnames[k], fieldname) == 0) {
        fidx = k;
        break;
      }
    }
    if (fidx >= 0) {
      AKSValue val = o->fieldvals[fidx];
      ValType vt = ValKind(val);
      if (vt == VALINT || vt == VALBOOL) {
        int64_t iv = ValToInt(val);
        uint64_t key = (field_num << 3) | 0;
        WriteProtoVarint(key, &buf, &len, &cap);
        WriteProtoVarint((uint64_t)iv, &buf, &len, &cap);
      } else if (vt == VALSTR) {
        const char *s = ValToStrPtr(val)->data;
        int slen = ValToStrPtr(val)->len;
        uint64_t key = (field_num << 3) | 2;
        WriteProtoVarint(key, &buf, &len, &cap);
        WriteProtoVarint((uint64_t)slen, &buf, &len, &cap);
        APPEND_BYTES(s, slen);
      }
    }
  }
  *out_len = len;
  return buf;
#undef APPEND_BYTE
#undef APPEND_BYTES
}

AKSValue ProtobufDecodeObjFunc(const char *bytes, int bytes_len,
                               AKSValue mapping, const char *typename) {
  AKSValue res = ValStruct(typename);
  AKSStruct *obj = ValToObj(res);
  if (ValKind(mapping) != VALSTRUCT)
    return res;
  AKSStruct *m = ValToObj(mapping);
  const uint8_t *ptr = (const uint8_t *)bytes;
  const uint8_t *end = ptr + bytes_len;
  int Error = 0;
  while (ptr < end) {
    uint64_t key = ReadProtoVarint(&ptr, end, &Error);
    if (Error)
      break;
    int field_num = (int)(key >> 3);
    int wire_type = (int)(key & 7);
    char field_num_str[32];
    snprintf(field_num_str, sizeof(field_num_str), "%d", field_num);
    int foundidx = -1;
    for (int k = 0; k < m->fieldcount; k++) {
      if (strcmp(m->fieldnames[k], field_num_str) == 0) {
        foundidx = k;
        break;
      }
    }
    const char *fieldname =
        (foundidx >= 0) ? ValToStrPtr(m->fieldvals[foundidx])->data : NULL;
    if (wire_type == 0) {
      uint64_t v = ReadProtoVarint(&ptr, end, &Error);
      if (Error)
        break;
      if (fieldname) {
        obj->fieldnames =
            realloc(obj->fieldnames, (obj->fieldcount + 1) * sizeof(char *));
        obj->fieldvals =
            realloc(obj->fieldvals, (obj->fieldcount + 1) * sizeof(AKSValue));
        obj->fieldnames[obj->fieldcount] = strdup(fieldname);
        obj->fieldvals[obj->fieldcount] = ValInt((int64_t)v);
        obj->fieldcount++;
      }
    } else if (wire_type == 2) {
      uint64_t slen = ReadProtoVarint(&ptr, end, &Error);
      if (Error)
        break;
      if (ptr + slen > end)
        break;
      char *s = malloc(slen + 1);
      memcpy(s, ptr, slen);
      s[slen] = '\0';
      ptr += slen;
      if (fieldname) {
        obj->fieldnames =
            realloc(obj->fieldnames, (obj->fieldcount + 1) * sizeof(char *));
        obj->fieldvals =
            realloc(obj->fieldvals, (obj->fieldcount + 1) * sizeof(AKSValue));
        obj->fieldnames[obj->fieldcount] = strdup(fieldname);
        obj->fieldvals[obj->fieldcount] = ValStrLen(s, (int)slen);
        obj->fieldcount++;
      }
      free(s);
    } else {
      break;
    }
  }
  return res;
}

int Utf8NextCodepoint(const uint8_t *s, int len, int *bytes_consumed) {
  if (len <= 0) {
    *bytes_consumed = 0;
    return 0;
  }
  uint8_t c = s[0];
  if (c < 0x80) {
    *bytes_consumed = 1;
    return c;
  }
  if ((c & 0xE0) == 0xC0) {
    if (len < 2) {
      *bytes_consumed = 1;
      return 0xFFFD;
    }
    *bytes_consumed = 2;
    return ((c & 0x1F) << 6) | (s[1] & 0x3F);
  }
  if ((c & 0xF0) == 0xE0) {
    if (len < 3) {
      *bytes_consumed = 1;
      return 0xFFFD;
    }
    *bytes_consumed = 3;
    return ((c & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
  }
  if ((c & 0xF8) == 0xF0) {
    if (len < 4) {
      *bytes_consumed = 1;
      return 0xFFFD;
    }
    *bytes_consumed = 4;
    return ((c & 0x07) << 18) | ((s[1] & 0x3F) << 12) | ((s[2] & 0x3F) << 6) |
           (s[3] & 0x3F);
  }
  *bytes_consumed = 1;
  return 0xFFFD;
}

static int Utf8EncodeCodepoint(int cp, char *out) {
  if (cp < 0)
    cp = 0xFFFD;
  if (cp < 0x80) {
    out[0] = (char)cp;
    return 1;
  }
  if (cp < 0x800) {
    out[0] = (char)(0xC0 | (cp >> 6));
    out[1] = (char)(0x80 | (cp & 0x3F));
    return 2;
  }
  if (cp < 0x10000) {
    out[0] = (char)(0xE0 | (cp >> 12));
    out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[2] = (char)(0x80 | (cp & 0x3F));
    return 3;
  }
  if (cp < 0x200000) {
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
  }
  out[0] = (char)0xEF;
  out[1] = (char)0xBF;
  out[2] = (char)0xBD;
  return 3;
}

int Utf8LenFunc(const char *str) {
  int len = (int)strlen(str);
  int count = 0;
  int pos = 0;
  while (pos < len) {
    int consumed = 0;
    Utf8NextCodepoint((const uint8_t *)str + pos, len - pos, &consumed);
    if (consumed <= 0)
      break;
    pos += consumed;
    count++;
  }
  return count;
}

char *Utf8CharAtFunc(const char *str, int target_idx) {
  int len = (int)strlen(str);
  int count = 0;
  int pos = 0;
  while (pos < len) {
    int consumed = 0;
    Utf8NextCodepoint((const uint8_t *)str + pos, len - pos, &consumed);
    if (consumed <= 0)
      break;
    if (count == target_idx) {
      char *res = malloc(consumed + 1);
      memcpy(res, str + pos, consumed);
      res[consumed] = '\0';
      return res;
    }
    pos += consumed;
    count++;
  }
  return strdup("");
}

int Utf8CodepointAtFunc(const char *str, int target_idx) {
  int len = (int)strlen(str);
  int count = 0;
  int pos = 0;
  while (pos < len) {
    int consumed = 0;
    int cp =
        Utf8NextCodepoint((const uint8_t *)str + pos, len - pos, &consumed);
    if (consumed <= 0)
      break;
    if (count == target_idx) {
      return cp;
    }
    pos += consumed;
    count++;
  }
  return -1;
}

/* ReProg declared in vm_stdlib.h */

/* Ensure prog->insts has room for at least (count + extra) entries.
 * MUST be used instead of bare realloc() so that prog->cap stays in sync.
 * re_emit() relies on prog->cap being the true allocated size; if anything
 * shrinks the allocation without updating cap, re_emit() will write past the
 * end of the buffer and silently corrupt the heap. */
static void ReGrow(ReProg *p, int extra) {
  int required = p->count + extra;
  if (required > p->cap) {
    while (p->cap < required)
      p->cap = p->cap == 0 ? 16 : p->cap * 2;
    p->insts = realloc(p->insts, p->cap * sizeof(ReInst));
  }
}

static void ReEmit(ReProg *p, ReOp op, int val, int target1, int target2) {
  if (p->count >= p->cap) {
    p->cap = p->cap == 0 ? 16 : p->cap * 2;
    p->insts = realloc(p->insts, p->cap * sizeof(ReInst));
  }
  ReInst *inst = &p->insts[p->count++];
  memset(inst, 0, sizeof(ReInst));
  inst->op = op;
  inst->val = val;
  inst->target1 = target1;
  inst->target2 = target2;
}

static int ParseReExpr(const char **pat, ReProg *prog);

static int ParseReClass(const char **pat, ReInst *inst) {
  inst->op = RE_CLASS;
  if (**pat == '^') {
    inst->class_negated = 1;
    (*pat)++;
  }
  while (**pat && **pat != ']') {
    if (**pat == '\\') {
      (*pat)++;
      char escaped = **pat;
      if (escaped == 'd') {
        for (int c = '0'; c <= '9'; c++)
          inst->class_bits[c / 8] |= (1 << (c % 8));
      } else if (escaped == 'w') {
        for (int c = 0; c < 256; c++) {
          if (isalnum(c) || c == '_')
            inst->class_bits[c / 8] |= (1 << (c % 8));
        }
      } else if (escaped == 's') {
        inst->class_bits[' ' / 8] |= (1 << (' ' % 8));
        inst->class_bits['\t' / 8] |= (1 << ('\t' % 8));
        inst->class_bits['\r' / 8] |= (1 << ('\r' % 8));
        inst->class_bits['\n' / 8] |= (1 << ('\n' % 8));
      } else {
        inst->class_bits[(uint8_t)escaped / 8] |= (1 << ((uint8_t)escaped % 8));
      }
      if (**pat)
        (*pat)++;
    } else {
      int start_cp = (uint8_t)**pat;
      if ((start_cp & 0x80) != 0) {
        int consumed = 0;
        start_cp = Utf8NextCodepoint((const uint8_t *)*pat, 4, &consumed);
        if (consumed > 0)
          *pat += consumed;
      } else {
        (*pat)++;
      }
      if (**pat == '-' && *(*pat + 1) && *(*pat + 1) != ']') {
        (*pat)++;
        int end_cp = (uint8_t)**pat;
        if ((end_cp & 0x80) != 0) {
          int consumed = 0;
          end_cp = Utf8NextCodepoint((const uint8_t *)*pat, 4, &consumed);
          if (consumed > 0)
            *pat += consumed;
        } else {
          (*pat)++;
        }
        if (start_cp < 256 && end_cp < 256) {
          for (int c = start_cp; c <= end_cp; c++) {
            inst->class_bits[c / 8] |= (1 << (c % 8));
          }
        } else {
          inst->class_ranges =
              realloc(inst->class_ranges,
                      (inst->class_range_count + 1) * sizeof(ReClassRange));
          inst->class_ranges[inst->class_range_count].start = start_cp;
          inst->class_ranges[inst->class_range_count].end = end_cp;
          inst->class_range_count++;
        }
      } else {
        if (start_cp < 256) {
          inst->class_bits[start_cp / 8] |= (1 << (start_cp % 8));
        } else {
          inst->class_ranges =
              realloc(inst->class_ranges,
                      (inst->class_range_count + 1) * sizeof(ReClassRange));
          inst->class_ranges[inst->class_range_count].start = start_cp;
          inst->class_ranges[inst->class_range_count].end = start_cp;
          inst->class_range_count++;
        }
      }
    }
  }
  if (**pat == ']')
    (*pat)++;
  return 1;
}

static int ParseReAtom(const char **pat, ReProg *prog) {
  if (**pat == '\0' || **pat == '|' || **pat == ')' || **pat == '*' ||
      **pat == '+' || **pat == '?') {
    return 0;
  }
  char c = **pat;
  if (c == '^') {
    (*pat)++;
    ReEmit(prog, RE_ANCHOR_START, 0, 0, 0);
    return 1;
  }
  if (c == '$') {
    (*pat)++;
    ReEmit(prog, RE_ANCHOR_END, 0, 0, 0);
    return 1;
  }
  if (c == '.') {
    (*pat)++;
    ReEmit(prog, RE_ANY, 0, 0, 0);
    return 1;
  }
  if (c == '(') {
    (*pat)++;
    int group_id = ++prog->save_count;
    ReEmit(prog, RE_SAVE, 2 * group_id, 0, 0);
    ParseReExpr(pat, prog);
    if (**pat == ')')
      (*pat)++;
    ReEmit(prog, RE_SAVE, 2 * group_id + 1, 0, 0);
    return 1;
  }
  if (c == '[') {
    (*pat)++;
    int pc = prog->count;
    ReEmit(prog, RE_CLASS, 0, 0, 0);
    ParseReClass(pat, &prog->insts[pc]);
    return 1;
  }
  if (c == '\\') {
    (*pat)++;
    char escaped = **pat;
    (*pat)++;
    if (escaped == 'd' || escaped == 'w' || escaped == 's' || escaped == 'D' ||
        escaped == 'W' || escaped == 'S') {
      int pc = prog->count;
      ReEmit(prog, RE_CLASS, 0, 0, 0);
      ReInst *inst = &prog->insts[pc];
      if (escaped == 'D' || escaped == 'W' || escaped == 'S')
        inst->class_negated = 1;
      char key = (escaped == 'd' || escaped == 'D')
                     ? 'd'
                     : ((escaped == 'w' || escaped == 'W') ? 'w' : 's');
      if (key == 'd') {
        for (int i = '0'; i <= '9'; i++)
          inst->class_bits[i / 8] |= (1 << (i % 8));
      } else if (key == 'w') {
        for (int i = 0; i < 256; i++) {
          if (isalnum(i) || i == '_')
            inst->class_bits[i / 8] |= (1 << (i % 8));
        }
      } else if (key == 's') {
        inst->class_bits[' ' / 8] |= (1 << (' ' % 8));
        inst->class_bits['\t' / 8] |= (1 << ('\t' % 8));
        inst->class_bits['\r' / 8] |= (1 << ('\r' % 8));
        inst->class_bits['\n' / 8] |= (1 << ('\n' % 8));
      }
      return 1;
    } else {
      ReEmit(prog, RE_CHAR, escaped, 0, 0);
      return 1;
    }
  }
  int cp = (uint8_t)c;
  if ((cp & 0x80) != 0) {
    int consumed = 0;
    cp = Utf8NextCodepoint((const uint8_t *)*pat, 4, &consumed);
    if (consumed > 0) {
      *pat += consumed;
      ReEmit(prog, RE_CHAR, cp, 0, 0);
      return 1;
    }
  }
  (*pat)++;
  ReEmit(prog, RE_CHAR, cp, 0, 0);
  return 1;
}

static int ParseReQuantifier(const char **pat, ReProg *prog) {
  int start_pc = prog->count;
  if (!ParseReAtom(pat, prog))
    return 0;
  int end_pc = prog->count;
  char q = **pat;
  if (q == '*' || q == '+' || q == '?') {
    (*pat)++;
    int len = end_pc - start_pc;
    if (q == '?') {
      ReGrow(prog, 1);
      memmove(&prog->insts[start_pc + 1], &prog->insts[start_pc],
              len * sizeof(ReInst));
      prog->count++;
      for (int k = start_pc + 1; k < prog->count; k++) {
        if (prog->insts[k].op == RE_SPLIT) {
          if (prog->insts[k].target1 >= start_pc)
            prog->insts[k].target1++;
          if (prog->insts[k].target2 >= start_pc)
            prog->insts[k].target2++;
        } else if (prog->insts[k].op == RE_JUMP) {
          if (prog->insts[k].val >= start_pc)
            prog->insts[k].val++;
        }
      }
      memset(&prog->insts[start_pc], 0, sizeof(ReInst));
      prog->insts[start_pc].op = RE_SPLIT;
      prog->insts[start_pc].target1 = start_pc + 1;
      prog->insts[start_pc].target2 = prog->count;
    } else if (q == '*') {
      ReGrow(prog, 2);
      memmove(&prog->insts[start_pc + 1], &prog->insts[start_pc],
              len * sizeof(ReInst));
      prog->count += 2;
      for (int k = start_pc + 1; k < start_pc + 1 + len; k++) {
        if (prog->insts[k].op == RE_SPLIT) {
          if (prog->insts[k].target1 >= start_pc)
            prog->insts[k].target1++;
          if (prog->insts[k].target2 >= start_pc)
            prog->insts[k].target2++;
        } else if (prog->insts[k].op == RE_JUMP) {
          if (prog->insts[k].val >= start_pc)
            prog->insts[k].val++;
        }
      }
      memset(&prog->insts[start_pc], 0, sizeof(ReInst));
      memset(&prog->insts[prog->count - 1], 0, sizeof(ReInst));
      prog->insts[start_pc].op = RE_SPLIT;
      prog->insts[start_pc].target1 = start_pc + 1;
      prog->insts[start_pc].target2 = prog->count;
      prog->insts[prog->count - 1].op = RE_JUMP;
      prog->insts[prog->count - 1].val = start_pc;
    } else if (q == '+') {
      ReEmit(prog, RE_SPLIT, 0, start_pc, prog->count + 1);
    }
  } else if (q == '{') {
    /* Bounded quantifiers: {n}, {n,}, {n,m}
     * The atom is already emitted at [start_pc, end_pc).
     * Strategy: duplicate the instruction block for each extra repetition,
     * adjusting internal SPLIT/JUMP targets by the copy offset each time.
     * RE_SAVE slot indices are logical (not PC values), so they need no
     * adjustment. */
    (*pat)++;                      /* consume '{' */
    int min_rep = 0, max_rep = -2; /* -2 sentinel = not set yet */
    while (**pat >= '0' && **pat <= '9') {
      min_rep = min_rep * 10 + (**pat - '0');
      (*pat)++;
    }
    if (**pat == ',') {
      (*pat)++; /* consume ',' */
      if (**pat == '}') {
        max_rep = -1; /* {n,} = unlimited upper bound */
      } else {
        max_rep = 0;
        while (**pat >= '0' && **pat <= '9') {
          max_rep = max_rep * 10 + (**pat - '0');
          (*pat)++;
        }
      }
    } else {
      max_rep = min_rep; /* {n} = exact repetition */
    }
    if (**pat == '}')
      (*pat)++; /* consume '}' */

    int atom_len = end_pc - start_pc;

    /* RE_COPY_ATOM(src): append a copy of the atom instruction block from
     * position src to the end of prog, adjusting internal jump offsets.
     * class_ranges arrays are deep-copied to avoid double-free. */
#define RE_COPY_ATOM(src_start)                                                \
  do {                                                                         \
    ReGrow(prog, atom_len);                                                    \
    int _src = (src_start);                                                    \
    int _dst = prog->count;                                                    \
    int _off = _dst - _src;                                                    \
    for (int _j = 0; _j < atom_len; _j++) {                                    \
      prog->insts[_dst + _j] = prog->insts[_src + _j];                         \
      if (prog->insts[_dst + _j].class_ranges &&                               \
          prog->insts[_dst + _j].class_range_count > 0) {                      \
        ReClassRange *_cr = malloc(prog->insts[_dst + _j].class_range_count *  \
                                   sizeof(ReClassRange));                      \
        memcpy(_cr, prog->insts[_src + _j].class_ranges,                       \
               prog->insts[_dst + _j].class_range_count *                      \
                   sizeof(ReClassRange));                                      \
        prog->insts[_dst + _j].class_ranges = _cr;                             \
      } else {                                                                 \
        prog->insts[_dst + _j].class_ranges = NULL;                            \
      }                                                                        \
      if (prog->insts[_dst + _j].op == RE_SPLIT) {                             \
        prog->insts[_dst + _j].target1 += _off;                                \
        prog->insts[_dst + _j].target2 += _off;                                \
      } else if (prog->insts[_dst + _j].op == RE_JUMP) {                       \
        prog->insts[_dst + _j].val += _off;                                    \
      }                                                                        \
    }                                                                          \
    prog->count += atom_len;                                                   \
  } while (0)

    if (min_rep == 0) {
      if (max_rep == 0) {
        /* {0}: match nothing  -  remove the emitted atom */
        prog->count = start_pc;
      } else if (max_rep == -1) {
        /* {0,} = '*': wrap atom in SPLIT+JUMP loop */
        ReGrow(prog, 2);
        memmove(&prog->insts[start_pc + 1], &prog->insts[start_pc],
                atom_len * sizeof(ReInst));
        prog->count += 2;
        for (int k = start_pc + 1; k < start_pc + 1 + atom_len; k++) {
          if (prog->insts[k].op == RE_SPLIT) {
            prog->insts[k].target1++;
            prog->insts[k].target2++;
          } else if (prog->insts[k].op == RE_JUMP) {
            prog->insts[k].val++;
          }
        }
        memset(&prog->insts[start_pc], 0, sizeof(ReInst));
        memset(&prog->insts[prog->count - 1], 0, sizeof(ReInst));
        prog->insts[start_pc].op = RE_SPLIT;
        prog->insts[start_pc].target1 = start_pc + 1;
        prog->insts[start_pc].target2 = prog->count;
        prog->insts[prog->count - 1].op = RE_JUMP;
        prog->insts[prog->count - 1].val = start_pc;
      } else {
        /* {0,m}: wrap original as optional, then add m-1 more optional copies
         */
        ReGrow(prog, 1);
        memmove(&prog->insts[start_pc + 1], &prog->insts[start_pc],
                atom_len * sizeof(ReInst));
        prog->count++;
        for (int k = start_pc + 1; k < prog->count; k++) {
          if (prog->insts[k].op == RE_SPLIT) {
            prog->insts[k].target1++;
            prog->insts[k].target2++;
          } else if (prog->insts[k].op == RE_JUMP) {
            prog->insts[k].val++;
          }
        }
        memset(&prog->insts[start_pc], 0, sizeof(ReInst));
        prog->insts[start_pc].op = RE_SPLIT;
        prog->insts[start_pc].target1 = start_pc + 1;
        prog->insts[start_pc].target2 = prog->count;
        int last_copy = start_pc + 1;
        for (int k = 1; k < max_rep; k++) {
          int split_pc = prog->count;
          ReEmit(prog, RE_SPLIT, 0, split_pc + 1, 0);
          int copy_start = prog->count;
          RE_COPY_ATOM(last_copy);
          prog->insts[split_pc].target2 = prog->count;
          last_copy = copy_start;
        }
      }
    } else {
      /* min_rep >= 1: first mandatory copy already at [start_pc, end_pc) */
      int last_copy = start_pc;
      for (int k = 1; k < min_rep; k++) {
        int copy_start = prog->count;
        RE_COPY_ATOM(last_copy);
        last_copy = copy_start;
      }
      if (max_rep == -1) {
        /* {n,}: SPLIT loops back into last mandatory copy, or exits */
        ReEmit(prog, RE_SPLIT, 0, last_copy, prog->count + 1);
      } else if (max_rep > min_rep) {
        /* {n,m}: emit (max-min) optional copies via SPLIT+copy */
        for (int k = 0; k < max_rep - min_rep; k++) {
          int split_pc = prog->count;
          ReEmit(prog, RE_SPLIT, 0, split_pc + 1, 0);
          int copy_start = prog->count;
          RE_COPY_ATOM(last_copy);
          prog->insts[split_pc].target2 = prog->count;
          last_copy = copy_start;
        }
      }
      /* max_rep == min_rep: exact  -  already done */
    }
#undef RE_COPY_ATOM
  }
  return 1;
}

static int ParseReConcat(const char **pat, ReProg *prog) {
  int count = 0;
  while (**pat && **pat != '|' && **pat != ')') {
    if (ParseReQuantifier(pat, prog)) {
      count++;
    } else {
      break;
    }
  }
  return count > 0;
}

static int ParseReExpr(const char **pat, ReProg *prog) {
  int start_pc = prog->count;
  if (!ParseReConcat(pat, prog))
    return 0;
  if (**pat == '|') {
    (*pat)++;
    int left_len = prog->count - start_pc;
    ReGrow(prog, 2);
    memmove(&prog->insts[start_pc + 1], &prog->insts[start_pc],
            left_len * sizeof(ReInst));
    prog->count += 2;
    for (int k = start_pc + 1; k < start_pc + 1 + left_len; k++) {
      if (prog->insts[k].op == RE_SPLIT) {
        if (prog->insts[k].target1 >= start_pc)
          prog->insts[k].target1++;
        if (prog->insts[k].target2 >= start_pc)
          prog->insts[k].target2++;
      } else if (prog->insts[k].op == RE_JUMP) {
        if (prog->insts[k].val >= start_pc)
          prog->insts[k].val++;
      }
    }
    memset(&prog->insts[start_pc], 0, sizeof(ReInst));
    prog->insts[start_pc].op = RE_SPLIT;
    prog->insts[start_pc].target1 = start_pc + 1;
    int jump_pc = prog->count - 1;
    memset(&prog->insts[jump_pc], 0, sizeof(ReInst));
    prog->insts[jump_pc].op = RE_JUMP;
    prog->insts[start_pc].target2 = prog->count;
    ParseReExpr(pat, prog);
    prog->insts[jump_pc].val = prog->count;
  }
  return 1;
}

ReProg CompileRegex(const char *pattern) {
  ReProg prog = {NULL, 0, 0, 0};
  ReEmit(&prog, RE_SAVE, 0, 0, 0);
  ParseReExpr(&pattern, &prog);
  ReEmit(&prog, RE_SAVE, 1, 0, 0);
  ReEmit(&prog, RE_MATCH, 0, 0, 0);
  return prog;
}

void FreeRegex(ReProg *prog) {
  for (int i = 0; i < prog->count; i++) {
    if (prog->insts[i].class_ranges) {
      free(prog->insts[i].class_ranges);
    }
  }
  free(prog->insts);
}

int MatchNFA(ReInst *program, int pc, const int *input, int input_len, int idx,
             int *saves, int save_count) {
  while (1) {
    ReInst inst = program[pc];
    switch (inst.op) {
    case RE_CHAR:
      if (idx >= input_len || input[idx] != inst.val)
        return 0;
      idx++;
      pc++;
      break;
    case RE_ANY:
      if (idx >= input_len || input[idx] == '\n')
        return 0;
      idx++;
      pc++;
      break;
    case RE_CLASS: {
      if (idx >= input_len)
        return 0;
      int cp = input[idx];
      int match = 0;
      if (cp < 256) {
        if ((inst.class_bits[cp / 8] & (1 << (cp % 8))) != 0)
          match = 1;
      } else {
        for (int r = 0; r < inst.class_range_count; r++) {
          if (cp >= inst.class_ranges[r].start &&
              cp <= inst.class_ranges[r].end) {
            match = 1;
            break;
          }
        }
      }
      if (inst.class_negated)
        match = !match;
      if (!match)
        return 0;
      idx++;
      pc++;
      break;
    }
    case RE_SPLIT: {
      int stack_saves[64];
      int *old_saves =
          (save_count <= 64) ? stack_saves : malloc(save_count * sizeof(int));
      memcpy(old_saves, saves, save_count * sizeof(int));
      if (MatchNFA(program, inst.target1, input, input_len, idx, saves,
                   save_count)) {
        if (old_saves != stack_saves)
          free(old_saves);
        return 1;
      }
      memcpy(saves, old_saves, save_count * sizeof(int));
      if (old_saves != stack_saves)
        free(old_saves);
      pc = inst.target2;
      break;
    }
    case RE_JUMP:
      pc = inst.val;
      break;
    case RE_SAVE: {
      int old_val = saves[inst.val];
      saves[inst.val] = idx;
      if (MatchNFA(program, pc + 1, input, input_len, idx, saves, save_count)) {
        return 1;
      }
      saves[inst.val] = old_val;
      return 0;
    }
    case RE_MATCH:
      return 1;
    case RE_ANCHOR_START:
      if (idx != 0)
        return 0;
      pc++;
      break;
    case RE_ANCHOR_END:
      if (idx != input_len)
        return 0;
      pc++;
      break;
    }
  }
}

int *StrToCodepoints(const char *str, int *out_len) {
  int len = (int)strlen(str);
  int *cps = malloc((len + 1) * sizeof(int));
  int count = 0;
  int pos = 0;
  while (pos < len) {
    int consumed = 0;
    int cp =
        Utf8NextCodepoint((const uint8_t *)str + pos, len - pos, &consumed);
    if (consumed <= 0)
      break;
    cps[count++] = cp;
    pos += consumed;
  }
  *out_len = count;
  return cps;
}

char *CodepointsToStr(const int *cps, int count) {
  size_t cap = 256;
  size_t len = 0;
  char *buf = malloc(cap);
  for (int i = 0; i < count; i++) {
    char temp[4];
    int bytes = Utf8EncodeCodepoint(cps[i], temp);
    while (len + bytes >= cap) {
      cap *= 2;
      buf = realloc(buf, cap);
    }
    memcpy(buf + len, temp, bytes);
    len += bytes;
  }
  buf[len] = '\0';
  return buf;
}

typedef struct {
  int composed;
  int decomposed1;
  int decomposed2;
  int compat1;
  int compat2;
} UnicodeMapping;

static const UnicodeMapping unicode_maps[] = {
    {0xC0, 'A', 0x0300, 0, 0}, {0xC1, 'A', 0x0301, 0, 0},
    {0xC2, 'A', 0x0302, 0, 0}, {0xC3, 'A', 0x0303, 0, 0},
    {0xC4, 'A', 0x0308, 0, 0}, {0xC5, 'A', 0x030A, 0, 0},
    {0xC7, 'C', 0x0327, 0, 0}, {0xC8, 'E', 0x0300, 0, 0},
    {0xC9, 'E', 0x0301, 0, 0}, {0xCA, 'E', 0x0302, 0, 0},
    {0xCB, 'E', 0x0308, 0, 0}, {0xCC, 'I', 0x0300, 0, 0},
    {0xCD, 'I', 0x0301, 0, 0}, {0xCE, 'I', 0x0302, 0, 0},
    {0xCF, 'I', 0x0308, 0, 0}, {0xD1, 'N', 0x0303, 0, 0},
    {0xD2, 'O', 0x0300, 0, 0}, {0xD3, 'O', 0x0301, 0, 0},
    {0xD4, 'O', 0x0302, 0, 0}, {0xD5, 'O', 0x0303, 0, 0},
    {0xD6, 'O', 0x0308, 0, 0}, {0xD9, 'U', 0x0300, 0, 0},
    {0xDA, 'U', 0x0301, 0, 0}, {0xDB, 'U', 0x0302, 0, 0},
    {0xDC, 'U', 0x0308, 0, 0}, {0xDD, 'Y', 0x0301, 0, 0},
    {0xE0, 'a', 0x0300, 0, 0}, {0xE1, 'a', 0x0301, 0, 0},
    {0xE2, 'a', 0x0302, 0, 0}, {0xE3, 'a', 0x0303, 0, 0},
    {0xE4, 'a', 0x0308, 0, 0}, {0xE5, 'a', 0x030A, 0, 0},
    {0xE7, 'c', 0x0327, 0, 0}, {0xE8, 'e', 0x0300, 0, 0},
    {0xE9, 'e', 0x0301, 0, 0}, {0xEA, 'e', 0x0302, 0, 0},
    {0xEB, 'e', 0x0308, 0, 0}, {0xEC, 'i', 0x0300, 0, 0},
    {0xED, 'i', 0x0301, 0, 0}, {0xEE, 'i', 0x0302, 0, 0},
    {0xEF, 'i', 0x0308, 0, 0}, {0xF1, 'n', 0x0303, 0, 0},
    {0xF2, 'o', 0x0300, 0, 0}, {0xF3, 'o', 0x0301, 0, 0},
    {0xF4, 'o', 0x0302, 0, 0}, {0xF5, 'o', 0x0303, 0, 0},
    {0xF6, 'o', 0x0308, 0, 0}, {0xF9, 'u', 0x0300, 0, 0},
    {0xFA, 'u', 0x0301, 0, 0}, {0xFB, 'u', 0x0302, 0, 0},
    {0xFC, 'u', 0x0308, 0, 0}, {0xFD, 'y', 0x0301, 0, 0},
    {0xFF, 'y', 0x0308, 0, 0}, {0xFB01, 'f', 'i', 0, 0},
    {0xFB02, 'f', 'l', 0, 0},  {0xB2, '2', 0, 0, 0},
    {0xB3, '3', 0, 0, 0},      {0xBD, '1', '/', '2', 0},
    {0xBC, '1', '/', '4', 0}};

static int FindDecomposition(int cp, int compat, int *out1, int *out2,
                             int *out3) {
  if (cp >= 0xAC00 && cp <= 0xD7A3) {
    int SIndex = cp - 0xAC00;
    int L = 0x1100 + SIndex / 588;
    int V = 0x1161 + (SIndex % 588) / 28;
    int T = 0x11A7 + SIndex % 28;
    *out1 = L;
    *out2 = V;
    if (SIndex % 28 != 0) {
      *out3 = T;
    } else {
      *out3 = 0;
    }
    return 1;
  }
  for (size_t i = 0; i < sizeof(unicode_maps) / sizeof(unicode_maps[0]); i++) {
    if (unicode_maps[i].composed == cp) {
      if (!compat && (cp == 0xFB01 || cp == 0xFB02 || cp == 0xB2 ||
                      cp == 0xB3 || cp == 0xBD || cp == 0xBC)) {
        continue;
      }
      *out1 = unicode_maps[i].decomposed1;
      *out2 = unicode_maps[i].decomposed2;
      *out3 = unicode_maps[i].compat1;
      return 1;
    }
  }
  return 0;
}

static int FindComposition(int cp1, int cp2) {
  if (cp1 >= 0x1100 && cp1 <= 0x1112 && cp2 >= 0x1161 && cp2 <= 0x1175) {
    int LIndex = cp1 - 0x1100;
    int VIndex = cp2 - 0x1161;
    return 0xAC00 + LIndex * 588 + VIndex * 28;
  }
  if (cp1 >= 0xAC00 && cp1 <= 0xD7A3 && cp2 >= 0x11A7 && cp2 <= 0x11C2) {
    int SIndex = cp1 - 0xAC00;
    if (SIndex % 28 == 0) {
      int TIndex = cp2 - 0x11A7;
      return cp1 + TIndex;
    }
  }
  for (size_t i = 0; i < sizeof(unicode_maps) / sizeof(unicode_maps[0]); i++) {
    int cp = unicode_maps[i].composed;
    if (cp == 0xFB01 || cp == 0xFB02 || cp == 0xB2 || cp == 0xB3 ||
        cp == 0xBD || cp == 0xBC) {
      continue;
    }
    if (unicode_maps[i].decomposed1 == cp1 &&
        unicode_maps[i].decomposed2 == cp2) {
      return unicode_maps[i].composed;
    }
  }
  return 0;
}

static int GetCcc(int cp) {
  if (cp >= 0x0300 && cp <= 0x036F) {
    if (cp == 0x0327)
      return 220;
    return 230;
  }
  return 0;
}

static int *NormalizeDecompose(const int *input, int input_len, int compat,
                               int *out_len) {
  int cap = input_len * 2 + 8;
  int *buf = malloc(cap * sizeof(int));
  int count = 0;
  for (int i = 0; i < input_len; i++) {
    int cp = input[i];
    int d1, d2, d3;
    if (FindDecomposition(cp, compat, &d1, &d2, &d3)) {
      if (count + 3 >= cap) {
        cap *= 2;
        buf = realloc(buf, cap * sizeof(int));
      }
      buf[count++] = d1;
      if (d2)
        buf[count++] = d2;
      if (d3)
        buf[count++] = d3;
    } else {
      if (count >= cap) {
        cap *= 2;
        buf = realloc(buf, cap * sizeof(int));
      }
      buf[count++] = cp;
    }
  }
  for (int i = 1; i < count; i++) {
    int ccc = GetCcc(buf[i]);
    if (ccc > 0) {
      int j = i;
      while (j > 0 && GetCcc(buf[j - 1]) > ccc) {
        int temp = buf[j];
        buf[j] = buf[j - 1];
        buf[j - 1] = temp;
        j--;
      }
    }
  }
  *out_len = count;
  return buf;
}

static int *NormalizeCompose(const int *input, int input_len, int *out_len) {
  int *buf = malloc((input_len + 1) * sizeof(int));
  int count = 0;
  if (input_len == 0) {
    *out_len = 0;
    return buf;
  }
  int starter = input[0];
  int starter_idx = 0;
  buf[count++] = starter;
  for (int i = 1; i < input_len; i++) {
    int cp = input[i];
    int ccc = GetCcc(cp);
    int composed = FindComposition(starter, cp);
    int blocked = 0;
    for (int j = starter_idx + 1; j < count; j++) {
      if (GetCcc(buf[j]) >= ccc) {
        blocked = 1;
        break;
      }
    }
    if (composed && !blocked) {
      starter = composed;
      buf[starter_idx] = starter;
    } else {
      buf[count++] = cp;
      if (ccc == 0) {
        starter = cp;
        starter_idx = count - 1;
      }
    }
  }
  *out_len = count;
  return buf;
}

char *UnicodeNormalizeFunc(const char *str, const char *form) {
  int len = 0;
  int *cps = StrToCodepoints(str, &len);
  int decomp_len = 0;
  int compat = (strcmp(form, "NFKC") == 0 || strcmp(form, "NFKD") == 0);
  int *decomp = NormalizeDecompose(cps, len, compat, &decomp_len);
  free(cps);
  if (strcmp(form, "NFD") == 0 || strcmp(form, "NFKD") == 0) {
    char *res = CodepointsToStr(decomp, decomp_len);
    free(decomp);
    return res;
  } else {
    int comp_len = 0;
    int *comp = NormalizeCompose(decomp, decomp_len, &comp_len);
    free(decomp);
    char *res = CodepointsToStr(comp, comp_len);
    free(comp);
    return res;
  }
}

#ifdef _WIN32
static wchar_t *Utf8ToUtf16(const char *str) {
  int len = MultiByteToWideChar(CP_UTF8, 0, str, -1, NULL, 0);
  wchar_t *wstr = malloc((len + 1) * sizeof(wchar_t));
  MultiByteToWideChar(CP_UTF8, 0, str, -1, wstr, len);
  return wstr; // Unicode ASCII-order: ä (U+00E4=228) vs z (U+007A=122) - 228 >
               // in Unicode order
}
int LocaleCompareFunc(const char *str1, const char *str2, const char *locale) {
  wchar_t *wstr1 = Utf8ToUtf16(str1);
  wchar_t *wstr2 = Utf8ToUtf16(str2);
  wchar_t *wloc = NULL;
  if (locale && locale[0] != '\0') {
    wloc = Utf8ToUtf16(locale);
  }
  int res = CompareStringEx(wloc ? wloc : LOCALE_NAME_USER_DEFAULT, 0, wstr1,
                            -1, wstr2, -1, NULL, NULL, 0);
  free(wstr1);
  free(wstr2);
  if (wloc)
    free(wloc);
  if (res == CSTR_LESS_THAN)
    return -1;
  if (res == CSTR_EQUAL)
    return 0;
  if (res == CSTR_GREATER_THAN)
    return 1;
  return 0;
}
#else
static uint32_t NextUtf8Codepoint(const unsigned char **pp) {
  const unsigned char *p = *pp;
  uint32_t c = p[0];
  if (c < 0x80) {
    *pp = p + 1;
    return c;
  }
  if ((c & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
    *pp = p + 2;
    return ((c & 0x1F) << 6) | (p[1] & 0x3F);
  }
  if ((c & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
    *pp = p + 3;
    return ((c & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
  }
  if ((c & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 &&
      (p[3] & 0xC0) == 0x80) {
    *pp = p + 4;
    return ((c & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) |
           (p[3] & 0x3F);
  }
  *pp = p + 1;
  return c;
}

static uint32_t FoldLatinPrimary(uint32_t cp) {
  if (cp >= 'A' && cp <= 'Z')
    return cp + ('a' - 'A');
  if ((cp >= 0xC0 && cp <= 0xC6) || (cp >= 0xE0 && cp <= 0xE6))
    return 'a';
  if (cp == 0xC7 || cp == 0xE7)
    return 'c';
  if ((cp >= 0xC8 && cp <= 0xCB) || (cp >= 0xE8 && cp <= 0xEB))
    return 'e';
  if ((cp >= 0xCC && cp <= 0xCF) || (cp >= 0xEC && cp <= 0xEF))
    return 'i';
  if (cp == 0xD1 || cp == 0xF1)
    return 'n';
  if ((cp >= 0xD2 && cp <= 0xD6) || cp == 0xD8 || (cp >= 0xF2 && cp <= 0xF6) ||
      cp == 0xF8)
    return 'o';
  if ((cp >= 0xD9 && cp <= 0xDC) || (cp >= 0xF9 && cp <= 0xFC))
    return 'u';
  if (cp == 0xDD || cp == 0xFD || cp == 0xFF)
    return 'y';
  if (cp == 0xDF)
    return 's';
  return cp;
}

static int FallbackUtf8LocaleCompare(const char *s1, const char *s2) {
  const unsigned char *p1 = (const unsigned char *)s1;
  const unsigned char *p2 = (const unsigned char *)s2;
  int tie = 0;
  while (*p1 && *p2) {
    uint32_t c1 = NextUtf8Codepoint(&p1);
    uint32_t c2 = NextUtf8Codepoint(&p2);
    uint32_t b1 = FoldLatinPrimary(c1);
    uint32_t b2 = FoldLatinPrimary(c2);
    if (b1 != b2)
      return (b1 < b2) ? -1 : 1;
    if (tie == 0 && c1 != c2)
      tie = (c1 < c2) ? -1 : 1;
  }
  if (*p1)
    return 1;
  if (*p2)
    return -1;
  return tie;
}

int LocaleCompareFunc(const char *str1, const char *str2, const char *locale) {
  int r = 0;
  if (locale && locale[0] != '\0') {
    char loc_utf8[128];
    snprintf(loc_utf8, sizeof(loc_utf8), "%s.UTF-8", locale);
    for (char *p = loc_utf8; *p; p++) {
      if (*p == '-')
        *p = '_';
    }
    locale_t loc = newlocale(LC_COLLATE_MASK, loc_utf8, (locale_t)0);
    if (!loc)
      loc = newlocale(LC_COLLATE_MASK, locale, (locale_t)0);
    if (loc) {
      r = strcoll_l(str1, str2, loc);
      freelocale(loc);
    } else {
      // Fallback when minimal OS environments lack installed locale data
      r = FallbackUtf8LocaleCompare(str1, str2);
    }
  } else {
    r = strcoll(str1, str2);
  }
  if (r < 0)
    return -1;
  if (r > 0)
    return 1;
  return 0;
}
#endif

void SimdOpArrays(AKSArray *a1, AKSArray *a2, AKSArray *res_arr, int count,
                  int op) {
  int i = 0;
#if defined(__AVX2__) || defined(_M_X64)
  for (; i <= count - 4; i += 4) {
    double temp1[4];
    double temp2[4];
    for (int j = 0; j < 4; j++) {
      temp1[j] = ValToFloat(a1->items[i + j]);
      temp2[j] = ValToFloat(a2->items[i + j]);
    }
    __m256d v1 = _mm256_loadu_pd(temp1);
    __m256d v2 = _mm256_loadu_pd(temp2);
    __m256d v_res;
    if (op == 0)
      v_res = _mm256_add_pd(v1, v2);
    else if (op == 1)
      v_res = _mm256_sub_pd(v1, v2);
    else if (op == 2)
      v_res = _mm256_mul_pd(v1, v2);
    else
      v_res = _mm256_div_pd(v1, v2);

    double temp_res[4];
    _mm256_storeu_pd(temp_res, v_res);
    for (int j = 0; j < 4; j++) {
      res_arr->items[i + j] = ValFloat(temp_res[j]);
    }
  }
#endif
  for (; i < count; i++) {
    double d1 = ValToFloat(a1->items[i]);
    double d2 = ValToFloat(a2->items[i]);
    double r;
    if (op == 0)
      r = d1 + d2;
    else if (op == 1)
      r = d1 - d2;
    else if (op == 2)
      r = d1 * d2;
    else
      r = (d2 == 0.0) ? 0.0 : d1 / d2;
    res_arr->items[i] = ValFloat(r);
  }
}

void SimdFmaArrays(AKSArray *a1, AKSArray *a2, AKSArray *a3, AKSArray *res_arr,
                   int count) {
  int i = 0;
#if defined(__AVX2__) || defined(_M_X64)
  for (; i <= count - 4; i += 4) {
    double temp1[4];
    double temp2[4];
    double temp3[4];
    for (int j = 0; j < 4; j++) {
      temp1[j] = ValToFloat(a1->items[i + j]);
      temp2[j] = ValToFloat(a2->items[i + j]);
      temp3[j] = ValToFloat(a3->items[i + j]);
    }
    __m256d v1 = _mm256_loadu_pd(temp1);
    __m256d v2 = _mm256_loadu_pd(temp2);
    __m256d v3 = _mm256_loadu_pd(temp3);
#if defined(__FMA__) || defined(_M_X64)
    __m256d v_res = _mm256_fmadd_pd(v1, v2, v3);
#else
    __m256d v_res = _mm256_add_pd(_mm256_mul_pd(v1, v2), v3);
#endif

    double temp_res[4];
    _mm256_storeu_pd(temp_res, v_res);
    for (int j = 0; j < 4; j++) {
      res_arr->items[i + j] = ValFloat(temp_res[j]);
    }
  }
#endif
  for (; i < count; i++) {
    double d1 = ValToFloat(a1->items[i]);
    double d2 = ValToFloat(a2->items[i]);
    double d3 = ValToFloat(a3->items[i]);
    res_arr->items[i] = ValFloat(d1 * d2 + d3);
  }
}

void MatrixMulC(int r1, int c1, double *d1, int r2, int c2, double *d2,
                double *res) {
  (void)r2;
  memset(res, 0, r1 * c2 * sizeof(double));
  for (int i = 0; i < r1; i++) {
    for (int k = 0; k < c1; k++) {
      double val1 = d1[i * c1 + k];
      int j = 0;
#if defined(__AVX2__) || defined(_M_X64)
      __m256d v_val1 = _mm256_set1_pd(val1);
      for (; j <= c2 - 4; j += 4) {
        __m256d v_d2 = _mm256_loadu_pd(&d2[k * c2 + j]);
        __m256d v_res = _mm256_loadu_pd(&res[i * c2 + j]);
#if defined(__FMA__) || defined(_M_X64)
        v_res = _mm256_fmadd_pd(v_val1, v_d2, v_res);
#else
        v_res = _mm256_add_pd(_mm256_mul_pd(v_val1, v_d2), v_res);
#endif
        _mm256_storeu_pd(&res[i * c2 + j], v_res);
      }
#endif
      for (; j < c2; j++) {
        res[i * c2 + j] += val1 * d2[k * c2 + j];
      }
    }
  }
}

int MatrixInverseC(int n, double *a, double *res) {
  double *temp = malloc(n * n * sizeof(double));
  memcpy(temp, a, n * n * sizeof(double));
  memset(res, 0, n * n * sizeof(double));
  for (int i = 0; i < n; i++)
    res[i * n + i] = 1.0;

  for (int i = 0; i < n; i++) {
    double max_val = fabs(temp[i * n + i]);
    int pivot = i;
    for (int r = i + 1; r < n; r++) {
      if (fabs(temp[r * n + i]) > max_val) {
        max_val = fabs(temp[r * n + i]);
        pivot = r;
      }
    }
    if (max_val < 1e-12) {
      free(temp);
      return 0;
    }
    if (pivot != i) {
      for (int col = 0; col < n; col++) {
        double t = temp[i * n + col];
        temp[i * n + col] = temp[pivot * n + col];
        temp[pivot * n + col] = t;
        t = res[i * n + col];
        res[i * n + col] = res[pivot * n + col];
        res[pivot * n + col] = t;
      }
    }
    double div = temp[i * n + i];
    for (int col = 0; col < n; col++) {
      temp[i * n + col] /= div;
      res[i * n + col] /= div;
    }
    for (int r = 0; r < n; r++) {
      if (r != i) {
        double factor = temp[r * n + i];
        for (int col = 0; col < n; col++) {
          temp[r * n + col] -= factor * temp[i * n + col];
          res[r * n + col] -= factor * res[i * n + col];
        }
      }
    }
  }
  free(temp);
  return 1;
}

int MatrixLuC(int n, double *a, double *L, double *U, double *P) {
  memset(L, 0, n * n * sizeof(double));
  memset(U, 0, n * n * sizeof(double));
  for (int i = 0; i < n; i++)
    P[i] = i;

  double *temp = malloc(n * n * sizeof(double));
  memcpy(temp, a, n * n * sizeof(double));

  for (int i = 0; i < n; i++) {
    double max_val = fabs(temp[i * n + i]);
    int pivot = i;
    for (int r = i + 1; r < n; r++) {
      if (fabs(temp[r * n + i]) > max_val) {
        max_val = fabs(temp[r * n + i]);
        pivot = r;
      }
    }
    if (pivot != i) {
      double temp_p = P[i];
      P[i] = P[pivot];
      P[pivot] = temp_p;
      for (int col = 0; col < n; col++) {
        double t = temp[i * n + col];
        temp[i * n + col] = temp[pivot * n + col];
        temp[pivot * n + col] = t;
      }
      for (int col = 0; col < i; col++) {
        double t = L[i * n + col];
        L[i * n + col] = L[pivot * n + col];
        L[pivot * n + col] = t;
      }
    }
    L[i * n + i] = 1.0;
    for (int r = i + 1; r < n; r++) {
      double factor = temp[r * n + i] /
                      (fabs(temp[i * n + i]) < 1e-15 ? 1e-15 : temp[i * n + i]);
      L[r * n + i] = factor;
      for (int col = i; col < n; col++) {
        temp[r * n + col] -= factor * temp[i * n + col];
      }
    }
  }
  for (int i = 0; i < n; i++) {
    for (int j = i; j < n; j++) {
      U[i * n + j] = temp[i * n + j];
    }
  }
  free(temp);
  return 1;
}

int MatrixCholeskyC(int n, double *a, double *L) {
  memset(L, 0, n * n * sizeof(double));
  for (int i = 0; i < n; i++) {
    for (int j = 0; j <= i; j++) {
      double sum = 0;
      for (int k = 0; k < j; k++) {
        sum += L[i * n + k] * L[j * n + k];
      }
      if (i == j) {
        double val = a[i * n + i] - sum;
        if (val <= 0)
          return 0;
        L[i * n + j] = sqrt(val);
      } else {
        L[i * n + j] = (a[i * n + j] - sum) / L[j * n + j];
      }
    }
  }
  return 1;
}

static void FFTReorder(double *real, double *imag, int n) {
  int j = 0;
  for (int i = 0; i < n; i++) {
    if (i < j) {
      double temp = real[i];
      real[i] = real[j];
      real[j] = temp;
      temp = imag[i];
      imag[i] = imag[j];
      imag[j] = temp;
    }
    int bit = n >> 1;
    while (j & bit) {
      j ^= bit;
      bit >>= 1;
    }
    j ^= bit;
  }
}

void FFTC(double *real, double *imag, int n, int inverse) {
  FFTReorder(real, imag, n);
  for (int len = 2; len <= n; len <<= 1) {
    double angle = 2.0 * 3.141592653589793 / len * (inverse ? 1.0 : -1.0);
    double wlen_real = cos(angle);
    double wlen_imag = sin(angle);
    for (int i = 0; i < n; i += len) {
      double w_real = 1.0;
      double w_imag = 0.0;
      for (int j = 0; j < len / 2; j++) {
        int u_idx = i + j;
        int v_idx = i + j + len / 2;
        double t_real = real[v_idx] * w_real - imag[v_idx] * w_imag;
        double t_imag = real[v_idx] * w_imag + imag[v_idx] * w_real;
        real[v_idx] = real[u_idx] - t_real;
        imag[v_idx] = imag[u_idx] - t_imag;
        real[u_idx] += t_real;
        imag[u_idx] += t_imag;
        double next_w_real = w_real * wlen_real - w_imag * wlen_imag;
        double next_w_imag = w_real * wlen_imag + w_imag * wlen_real;
        w_real = next_w_real;
        w_imag = next_w_imag;
      }
    }
  }
  if (inverse) {
    for (int i = 0; i < n; i++) {
      real[i] /= n;
      imag[i] /= n;
    }
  }
}

char *BigIntAddC(const char *s1, const char *s2) {
  int len1 = (int)strlen(s1);
  int len2 = (int)strlen(s2);
  int max_len = len1 > len2 ? len1 : len2;
  char *res = malloc(max_len + 2);
  res[max_len + 1] = '\0';
  int carry = 0, idx = max_len;
  int i = len1 - 1, j = len2 - 1;
  while (i >= 0 || j >= 0 || carry) {
    int d1 = i >= 0 ? s1[i--] - '0' : 0;
    int d2 = j >= 0 ? s2[j--] - '0' : 0;
    int sum = d1 + d2 + carry;
    res[idx--] = (sum % 10) + '0';
    carry = sum / 10;
  }
  if (idx == 0) {
    memmove(res, res + 1, max_len + 1);
    return res;
  }
  char *final_res = strdup(res + idx + 1);
  free(res);
  return final_res;
}

int BigIntCmpC(const char *s1, const char *s2) {
  while (*s1 == '0' && *(s1 + 1))
    s1++;
  while (*s2 == '0' && *(s2 + 1))
    s2++;
  int len1 = (int)strlen(s1);
  int len2 = (int)strlen(s2);
  if (len1 != len2)
    return len1 < len2 ? -1 : 1;
  return strcmp(s1, s2);
}

char *BigIntSubC(const char *s1, const char *s2) {
  int len1 = (int)strlen(s1);
  int len2 = (int)strlen(s2);
  char *res = malloc(len1 + 1);
  res[len1] = '\0';
  int borrow = 0, idx = len1 - 1;
  int i = len1 - 1, j = len2 - 1;
  while (i >= 0) {
    int d1 = s1[i--] - '0' - borrow;
    int d2 = j >= 0 ? s2[j--] - '0' : 0;
    if (d1 < d2) {
      d1 += 10;
      borrow = 1;
    } else {
      borrow = 0;
    }
    res[idx--] = (d1 - d2) + '0';
  }
  int start = 0;
  while (res[start] == '0' && res[start + 1])
    start++;
  char *final_res = strdup(res + start);
  free(res);
  return final_res;
}

char *BigIntMulC(const char *s1, const char *s2) {
  int len1 = (int)strlen(s1);
  int len2 = (int)strlen(s2);
  int *temp = calloc(len1 + len2, sizeof(int));
  for (int i = len1 - 1; i >= 0; i--) {
    for (int j = len2 - 1; j >= 0; j--) {
      int mul = (s1[i] - '0') * (s2[j] - '0');
      int sum = mul + temp[i + j + 1];
      temp[i + j + 1] = sum % 10;
      temp[i + j] += sum / 10;
    }
  }
  char *res = malloc(len1 + len2 + 1);
  int idx = 0;
  int i = 0;
  while (i < len1 + len2 && temp[i] == 0)
    i++;
  if (i == len1 + len2) {
    free(temp);
    return strdup("0");
  }
  for (; i < len1 + len2; i++) {
    res[idx++] = temp[i] + '0';
  }
  res[idx] = '\0';
  free(temp);
  return res;
}

char *BigIntDivC(const char *s1, const char *s2, char **rem) {
  int len1 = (int)strlen(s1);
  if (strcmp(s2, "0") == 0) {
    *rem = strdup("0");
    return strdup("0");
  }
  char *q = malloc(len1 + 1);
  int q_idx = 0;
  char *current = strdup("0");
  for (int i = 0; i < len1; i++) {
    char digit[2] = {s1[i], '\0'};
    char *next_temp = BigIntMulC(current, "10");
    free(current);
    current = BigIntAddC(next_temp, digit);
    free(next_temp);

    int count = 0;
    while (BigIntCmpC(current, s2) >= 0) {
      char *next_sub = BigIntSubC(current, s2);
      free(current);
      current = next_sub;
      count++;
    }
    q[q_idx++] = count + '0';
  }
  q[q_idx] = '\0';
  int start = 0;
  while (q[start] == '0' && q[start + 1])
    start++;
  char *final_q = strdup(q + start);
  free(q);
  *rem = current;
  return final_q;
}

