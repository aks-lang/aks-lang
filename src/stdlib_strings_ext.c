// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "vm_stdlib.h"
#include "crypto_internal.h"

static AKSValue AksDerivedStrLen(const char *s, int len, int is_sec) {
  return is_sec ? ValSecretStrLen(s, len) : ValStrLen(s, len);
}

static AKSValue AksDerivedStr(const char *s, int is_sec) {
  if (!s)
    return is_sec ? ValSecretStrLen("", 0) : ValStr("");
  return is_sec ? ValSecretStrLen(s, (int)strlen(s)) : ValStr(s);
}

static int AksValHasSecret(AKSValue v, int depth) {
  if (depth > 128)
    return 0;
  ValType vt = ValKind(v);
  if (vt == VALSTR) {
    AKSString *s = ValToStrPtr(v);
    return (s && s->is_secret) ? 1 : 0;
  }
  if (vt == VALARR || vt == VALTUPLE) {
    AKSArray *a = ValToArr(v);
    if (!a)
      return 0;
    for (int i = 0; i < a->count; i++) {
      if (AksValHasSecret(a->items[i], depth + 1))
        return 1;
    }
  } else if (vt == VALSTRUCT) {
    AKSStruct *st = ValToObj(v);
    if (!st)
      return 0;
    for (int i = 0; i < st->fieldcount; i++) {
      if (AksValHasSecret(st->fieldvals[i], depth + 1))
        return 1;
    }
  }
  return 0;
}

int ExecuteStdlibStringsExt(VM *vm, VMTask *task, const char *name, int argc, AKSValue **stacktopptr) {
  (void)vm;
  AKSValue *stacktop = *stacktopptr;
  AKSValue *stacklimit = task->stack + (task->stackcap > 0 ? task->stackcap : MAXSTACK);
#define PUSH(val) AKS_STDLIB_PUSH(val)
#define POP() AKS_STDLIB_POP()

  if (strcmp(name, "split") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: split() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue sep = POP();
    AKSValue strval = POP();
    if (ValKind(strval) != VALSTR || ValKind(sep) != VALSTR) {
      fprintf(stderr, "Runtime error: split() arguments must be strings\n");
      ValFree(&sep);
      ValFree(&strval);
      return -1;
    }
    AKSValue arrval = ValArr(4);
    AKSString *src_sp = ValToStrPtr(strval);
    int is_sec = (src_sp && src_sp->is_secret);
    const char *s = src_sp->data;
    const char *d = ValToStrPtr(sep)->data;
    int dlen = (int)strlen(d);
    if (dlen == 0) {
      for (int i = 0; i < src_sp->len; i++) {
        char tmp[2] = {s[i], '\0'};
        AKSValue item = AksDerivedStrLen(tmp, 1, is_sec);
        if (is_sec)
          AksCryptoSecureZero(tmp, sizeof(tmp));
        AKSArray *a = ValToArr(arrval);
        if (a->count >= a->capacity) {
          a->capacity = a->capacity == 0 ? 4 : a->capacity * 2;
          a->items = realloc(a->items, a->capacity * sizeof(AKSValue));
        }
        a->items[a->count++] = item;
      }
    } else {
      const char *current = s;
      const char *next;
      while ((next = strstr(current, d)) != NULL) {
        int partlen = (int)(next - current);
        char *part = malloc(partlen + 1);
        memcpy(part, current, partlen);
        part[partlen] = '\0';
        AKSValue item = AksDerivedStrLen(part, partlen, is_sec);
        if (is_sec && partlen > 0)
          AksCryptoSecureZero(part, (size_t)partlen);
        free(part);
        AKSArray *a = ValToArr(arrval);
        if (a->count >= a->capacity) {
          a->capacity = a->capacity == 0 ? 4 : a->capacity * 2;
          a->items = realloc(a->items, a->capacity * sizeof(AKSValue));
        }
        a->items[a->count++] = item;
        current = next + dlen;
      }
      AKSValue item = AksDerivedStr(current, is_sec);
      AKSArray *a = ValToArr(arrval);
      if (a->count >= a->capacity) {
        a->capacity = a->capacity == 0 ? 4 : a->capacity * 2;
        a->items = realloc(a->items, a->capacity * sizeof(AKSValue));
      }
      a->items[a->count++] = item;
    }
    PUSH(arrval);
    ValFree(&sep);
    ValFree(&strval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "replace") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: replace() expects 3 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue newval = POP();
    AKSValue oldval = POP();
    AKSValue strval = POP();
    if (ValKind(strval) != VALSTR || ValKind(oldval) != VALSTR ||
        ValKind(newval) != VALSTR) {
      fprintf(stderr, "Runtime error: replace() arguments must be strings\n");
      ValFree(&newval);
      ValFree(&oldval);
      ValFree(&strval);
      return -1;
    }
    AKSString *sp = ValToStrPtr(strval);
    AKSString *np = ValToStrPtr(newval);
    int is_sec = (sp->is_secret || np->is_secret);
    const char *s = sp->data;
    const char *o = ValToStrPtr(oldval)->data;
    const char *n = np->data;
    int olen = (int)strlen(o);
    int nlen = (int)strlen(n);
    if (olen == 0) {
      PUSH(ValCopy(strval));
    } else {
      int occurrences = 0;
      const char *temp = s;
      while ((temp = strstr(temp, o)) != NULL) {
        occurrences++;
        temp += olen;
      }
      size_t outlen = strlen(s) + occurrences * (nlen - olen);
      char *out = malloc(outlen + 1);
      char *dest = out;
      const char *current = s;
      const char *next;
      while ((next = strstr(current, o)) != NULL) {
        int partlen = (int)(next - current);
        memcpy(dest, current, partlen);
        dest += partlen;
        memcpy(dest, n, nlen);
        dest += nlen;
        current = next + olen;
      }
      strcpy(dest, current);
      PUSH(AksDerivedStrLen(out, (int)outlen, is_sec));
      if (is_sec && outlen > 0)
        AksCryptoSecureZero(out, outlen);
      free(out);
    }
    ValFree(&newval);
    ValFree(&oldval);
    ValFree(&strval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "trim") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: trim() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue strval = POP();
    if (ValKind(strval) != VALSTR) {
      fprintf(stderr, "Runtime error: trim() argument must be a string\n");
      ValFree(&strval);
      return -1;
    }
    AKSString *sp = ValToStrPtr(strval);
    int is_sec = (sp && sp->is_secret);
    const char *s = sp->data;
    while (*s && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')) {
      s++;
    }
    int len = (int)strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                       s[len - 1] == '\r' || s[len - 1] == '\n')) {
      len--;
    }
    char *trimmed = malloc(len + 1);
    memcpy(trimmed, s, len);
    trimmed[len] = '\0';
    PUSH(AksDerivedStrLen(trimmed, len, is_sec));
    if (is_sec && len > 0)
      AksCryptoSecureZero(trimmed, (size_t)len);
    free(trimmed);
    ValFree(&strval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "trim_start") == 0 || strcmp(name, "trim_left") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: trim_start() expects 1 argument, got %d\n", argc);
      return -1;
    }
    AKSValue strval = POP();
    if (ValKind(strval) != VALSTR) {
      fprintf(stderr,
              "Runtime error: trim_start() argument must be a string\n");
      ValFree(&strval);
      return -1;
    }
    AKSString *sp = ValToStrPtr(strval);
    int is_sec = (sp && sp->is_secret);
    const char *s = sp->data;
    while (*s && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')) {
      s++;
    }
    PUSH(AksDerivedStr(s, is_sec));
    ValFree(&strval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "trim_end") == 0 || strcmp(name, "trim_right") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: trim_end() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue strval = POP();
    if (ValKind(strval) != VALSTR) {
      fprintf(stderr, "Runtime error: trim_end() argument must be a string\n");
      ValFree(&strval);
      return -1;
    }
    AKSString *sp = ValToStrPtr(strval);
    int is_sec = (sp && sp->is_secret);
    const char *s = sp->data;
    int len = sp->len;
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                       s[len - 1] == '\r' || s[len - 1] == '\n')) {
      len--;
    }
    PUSH(AksDerivedStrLen(s, len, is_sec));
    ValFree(&strval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "lines") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: lines() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue strval = POP();
    if (ValKind(strval) != VALSTR) {
      fprintf(stderr, "Runtime error: lines() argument must be a string\n");
      ValFree(&strval);
      return -1;
    }
    AKSValue arrval = ValArr(4);
    AKSString *sp = ValToStrPtr(strval);
    int is_sec = (sp && sp->is_secret);
    const char *s = sp->data;
    const char *cur = s;
    while (*cur) {
      const char *next = strchr(cur, '\n');
      if (next) {
        int linelen = (int)(next - cur);
        if (linelen > 0 && cur[linelen - 1] == '\r') {
          linelen--;
        }
        AKSValue item = AksDerivedStrLen(cur, linelen, is_sec);
        AKSArray *a = ValToArr(arrval);
        if (a->count >= a->capacity) {
          a->capacity = a->capacity == 0 ? 4 : a->capacity * 2;
          a->items = realloc(a->items, a->capacity * sizeof(AKSValue));
        }
        a->items[a->count++] = item;
        cur = next + 1;
      } else {
        int linelen = (int)strlen(cur);
        if (linelen > 0 && cur[linelen - 1] == '\r') {
          linelen--;
        }
        AKSValue item = AksDerivedStrLen(cur, linelen, is_sec);
        AKSArray *a = ValToArr(arrval);
        if (a->count >= a->capacity) {
          a->capacity = a->capacity == 0 ? 4 : a->capacity * 2;
          a->items = realloc(a->items, a->capacity * sizeof(AKSValue));
        }
        a->items[a->count++] = item;
        break;
      }
    }
    PUSH(arrval);
    ValFree(&strval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "chars") == 0 || strcmp(name, "Utf8ToChars") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: chars() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue strval = POP();
    if (ValKind(strval) != VALSTR) {
      fprintf(stderr, "Runtime error: chars() argument must be a string\n");
      ValFree(&strval);
      return -1;
    }
    AKSValue arrval = ValArr(4);
    AKSString *sp = ValToStrPtr(strval);
    int is_sec = (sp && sp->is_secret);
    const unsigned char *s = (const unsigned char *)sp->data;
    int blen = sp->len;
    int i = 0;
    while (i < blen) {
      int step = 1;
      unsigned char c = s[i];
      if (c < 0x80)
        step = 1;
      else if ((c & 0xE0) == 0xC0)
        step = 2;
      else if ((c & 0xF0) == 0xE0)
        step = 3;
      else if ((c & 0xF8) == 0xF0)
        step = 4;
      if (i + step > blen)
        step = blen - i;
      AKSValue item = AksDerivedStrLen((const char *)(s + i), step, is_sec);
      AKSArray *a = ValToArr(arrval);
      if (a->count >= a->capacity) {
        a->capacity = a->capacity == 0 ? 4 : a->capacity * 2;
        a->items = realloc(a->items, a->capacity * sizeof(AKSValue));
      }
      a->items[a->count++] = item;
      i += step;
    }
    PUSH(arrval);
    ValFree(&strval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "repeat_str") == 0 || strcmp(name, "repeat") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: %s() expects 2 arguments, got %d\n", name,
              argc);
      return -1;
    }
    AKSValue countval = POP();
    AKSValue strval = POP();
    if (ValKind(strval) != VALSTR || ValKind(countval) != VALINT) {
      fprintf(stderr, "Runtime error: repeat_str() expects (string, int)\n");
      ValFree(&countval);
      ValFree(&strval);
      return -1;
    }
    int64_t count = ValToInt(countval);
    if (count <= 0) {
      PUSH(ValStr(""));
    } else {
      AKSString *src = ValToStrPtr(strval);
      int is_sec = (src && src->is_secret);
      size_t total_len = (size_t)src->len * (size_t)count;
      char *buf = (char *)malloc(total_len + 1);
      if (buf) {
        for (int64_t k = 0; k < count; k++) {
          memcpy(buf + (size_t)k * src->len, src->data, src->len);
        }
        buf[total_len] = '\0';
        PUSH(AksDerivedStrLen(buf, (int)total_len, is_sec));
        if (is_sec && total_len > 0)
          AksCryptoSecureZero(buf, total_len);
        free(buf);
      } else {
        PUSH(ValStr(""));
      }
    }
    ValFree(&countval);
    ValFree(&strval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Utf8Len") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: Utf8Len() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue strval = POP();
    if (ValKind(strval) != VALSTR) {
      fprintf(stderr, "Runtime error: Utf8Len() argument must be a string\n");
      ValFree(&strval);
      return -1;
    }
    const unsigned char *s = (const unsigned char *)ValToStrPtr(strval)->data;
    int blen = ValToStrPtr(strval)->len;
    int count = 0;
    int i = 0;
    while (i < blen) {
      int step = 1;
      unsigned char c = s[i];
      if (c < 0x80)
        step = 1;
      else if ((c & 0xE0) == 0xC0)
        step = 2;
      else if ((c & 0xF0) == 0xE0)
        step = 3;
      else if ((c & 0xF8) == 0xF0)
        step = 4;
      if (i + step > blen)
        step = blen - i;
      i += step;
      count++;
    }
    PUSH(ValInt(count));
    ValFree(&strval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Utf8CharAt") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: Utf8CharAt() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue idxval = POP();
    AKSValue strval = POP();
    if (ValKind(strval) != VALSTR || ValKind(idxval) != VALINT) {
      fprintf(stderr, "Runtime error: Utf8CharAt() expects (string, int)\n");
      ValFree(&idxval);
      ValFree(&strval);
      return -1;
    }
    int64_t target_idx = ValToInt(idxval);
    AKSString *sp = ValToStrPtr(strval);
    int is_sec = (sp && sp->is_secret);
    const unsigned char *s = (const unsigned char *)sp->data;
    int blen = sp->len;
    int cur_idx = 0;
    int i = 0;
    AKSValue res = ValNull();
    while (i < blen) {
      int step = 1;
      unsigned char c = s[i];
      if (c < 0x80)
        step = 1;
      else if ((c & 0xE0) == 0xC0)
        step = 2;
      else if ((c & 0xF0) == 0xE0)
        step = 3;
      else if ((c & 0xF8) == 0xF0)
        step = 4;
      if (i + step > blen)
        step = blen - i;
      if (cur_idx == target_idx) {
        res = AksDerivedStrLen((const char *)(s + i), step, is_sec);
        break;
      }
      i += step;
      cur_idx++;
    }
    if (ValKind(res) == VALNULL) {
      res = ValStr("");
    }
    PUSH(res);
    ValFree(&idxval);
    ValFree(&strval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Utf8CodepointAt") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: Utf8CodepointAt() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue idxval = POP();
    AKSValue strval = POP();
    if (ValKind(strval) != VALSTR || ValKind(idxval) != VALINT) {
      fprintf(stderr,
              "Runtime error: Utf8CodepointAt() expects (string, int)\n");
      ValFree(&idxval);
      ValFree(&strval);
      return -1;
    }
    int64_t target_idx = ValToInt(idxval);
    const unsigned char *s = (const unsigned char *)ValToStrPtr(strval)->data;
    int blen = ValToStrPtr(strval)->len;
    int cur_idx = 0;
    int i = 0;
    int64_t codepoint = -1;
    while (i < blen) {
      int step = 1;
      unsigned char c = s[i];
      uint32_t cp = 0;
      if (c < 0x80) {
        step = 1;
        cp = c;
      } else if ((c & 0xE0) == 0xC0) {
        step = 2;
        if (i + 1 < blen)
          cp = ((c & 0x1F) << 6) | (s[i + 1] & 0x3F);
      } else if ((c & 0xF0) == 0xE0) {
        step = 3;
        if (i + 2 < blen)
          cp =
              ((c & 0x0F) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F);
      } else if ((c & 0xF8) == 0xF0) {
        step = 4;
        if (i + 3 < blen)
          cp = ((c & 0x07) << 18) | ((s[i + 1] & 0x3F) << 12) |
               ((s[i + 2] & 0x3F) << 6) | (s[i + 3] & 0x3F);
      }
      if (i + step > blen)
        step = blen - i;
      if (cur_idx == target_idx) {
        codepoint = (int64_t)cp;
        break;
      }
      i += step;
      cur_idx++;
    }
    PUSH(ValInt(codepoint));
    ValFree(&idxval);
    ValFree(&strval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Utf8FromCodepoints") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: Utf8FromCodepoints() expects 1 argument, got %d\n",
          argc);
      return -1;
    }
    AKSValue arrval = POP();
    if (ValKind(arrval) != VALARR) {
      fprintf(stderr, "Runtime error: Utf8FromCodepoints() argument must be an "
                      "array of ints\n");
      ValFree(&arrval);
      return -1;
    }
    AKSArray *a = ValToArr(arrval);
    size_t cap = a->count * 4 + 4;
    unsigned char *buf = (unsigned char *)malloc(cap);
    size_t len = 0;
    if (buf) {
      for (int k = 0; k < a->count; k++) {
        AKSValue el = a->items[k];
        if (ValKind(el) == VALINT) {
          uint32_t cp = (uint32_t)ValToInt(el);
          if (len + 4 >= cap) {
            cap = cap * 2 + 16;
            buf = (unsigned char *)realloc(buf, cap);
          }
          if (cp < 0x80) {
            buf[len++] = (unsigned char)cp;
          } else if (cp < 0x800) {
            buf[len++] = (unsigned char)(0xC0 | (cp >> 6));
            buf[len++] = (unsigned char)(0x80 | (cp & 0x3F));
          } else if (cp < 0x10000) {
            buf[len++] = (unsigned char)(0xE0 | (cp >> 12));
            buf[len++] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
            buf[len++] = (unsigned char)(0x80 | (cp & 0x3F));
          } else if (cp < 0x110000) {
            buf[len++] = (unsigned char)(0xF0 | (cp >> 18));
            buf[len++] = (unsigned char)(0x80 | ((cp >> 12) & 0x3F));
            buf[len++] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
            buf[len++] = (unsigned char)(0x80 | (cp & 0x3F));
          }
        }
      }
      buf[len] = '\0';
      PUSH(ValStrLen((char *)buf, (int)len));
      free(buf);
    } else {
      PUSH(ValStr(""));
    }
    ValFree(&arrval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "lower") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: lower() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue strval = POP();
    if (ValKind(strval) != VALSTR) {
      fprintf(stderr, "Runtime error: lower() argument must be a string\n");
      ValFree(&strval);
      return -1;
    }
    AKSString *sp = ValToStrPtr(strval);
    int is_sec = (sp && sp->is_secret);
    char *buf = strdup(sp->data);
    size_t blen = strlen(buf);
    for (size_t i = 0; i < blen; i++) {
      if (buf[i] >= 'A' && buf[i] <= 'Z') {
        buf[i] = buf[i] + 32;
      }
    }
    PUSH(AksDerivedStrLen(buf, (int)blen, is_sec));
    if (is_sec && blen > 0)
      AksCryptoSecureZero(buf, blen);
    free(buf);
    ValFree(&strval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "upper") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: upper() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue strval = POP();
    if (ValKind(strval) != VALSTR) {
      fprintf(stderr, "Runtime error: upper() argument must be a string\n");
      ValFree(&strval);
      return -1;
    }
    AKSString *sp = ValToStrPtr(strval);
    int is_sec = (sp && sp->is_secret);
    char *buf = strdup(sp->data);
    size_t blen = strlen(buf);
    for (size_t i = 0; i < blen; i++) {
      if (buf[i] >= 'a' && buf[i] <= 'z') {
        buf[i] = buf[i] - 32;
      }
    }
    PUSH(AksDerivedStrLen(buf, (int)blen, is_sec));
    if (is_sec && blen > 0)
      AksCryptoSecureZero(buf, blen);
    free(buf);
    ValFree(&strval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "find") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: find() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue sub = POP();
    AKSValue strval = POP();
    if (ValKind(strval) != VALSTR || ValKind(sub) != VALSTR) {
      fprintf(stderr, "Runtime error: find() arguments must be strings\n");
      ValFree(&sub);
      ValFree(&strval);
      return -1;
    }
    const char *found =
        strstr(ValToStrPtr(strval)->data, ValToStrPtr(sub)->data);
    if (found) {
      PUSH(ValInt((int64_t)(found - ValToStrPtr(strval)->data)));
    } else {
      PUSH(ValInt(-1));
    }
    ValFree(&sub);
    ValFree(&strval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "starts") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: starts() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue prefix = POP();
    AKSValue strval = POP();
    if (ValKind(strval) != VALSTR || ValKind(prefix) != VALSTR) {
      fprintf(stderr, "Runtime error: starts() arguments must be strings\n");
      ValFree(&prefix);
      ValFree(&strval);
      return -1;
    }
    int matches = (strncmp(ValToStrPtr(strval)->data, ValToStrPtr(prefix)->data,
                           ValToStrPtr(prefix)->len) == 0);
    PUSH(ValBool(matches));
    ValFree(&prefix);
    ValFree(&strval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ends") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: ends() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue suffix = POP();
    AKSValue strval = POP();
    if (ValKind(strval) != VALSTR || ValKind(suffix) != VALSTR) {
      fprintf(stderr, "Runtime error: ends() arguments must be strings\n");
      ValFree(&suffix);
      ValFree(&strval);
      return -1;
    }
    int matches = 0;
    if (ValToStrPtr(strval)->len >= ValToStrPtr(suffix)->len) {
      matches = (strcmp(ValToStrPtr(strval)->data + ValToStrPtr(strval)->len -
                            ValToStrPtr(suffix)->len,
                        ValToStrPtr(suffix)->data) == 0);
    }
    PUSH(ValBool(matches));
    ValFree(&suffix);
    ValFree(&strval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "sort") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: sort() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arrval = POP();
    if (ValKind(arrval) != VALARR) {
      fprintf(stderr, "Runtime error: sort() argument must be an array\n");
      ValFree(&arrval);
      return -1;
    }
    AKSArray *arr = ValToArr(arrval);
    if (arr->isslice || arr->has_slices) {
      AksArrayEnsureCapacity(arr, arr->count);
    }
    qsort(arr->items, arr->count, sizeof(AKSValue), CompareAKSVals);
    PUSH(arrval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Concatenate") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: Concatenate() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue b = POP();
    AKSValue a = POP();
    if (ValKind(a) != VALARR || ValKind(b) != VALARR) {
      fprintf(stderr,
              "Runtime error: Concatenate() arguments must be arrays\n");
      ValFree(&a);
      ValFree(&b);
      return -1;
    }
    int total = ValToArr(a)->count + ValToArr(b)->count;
    AKSValue res = ValArr(total);
    ValToArr(res)->count = total;
    for (int i = 0; i < ValToArr(a)->count; i++) {
      ValToArr(res)->items[i] = ValCopy(ValToArr(a)->items[i]);
    }
    for (int i = 0; i < ValToArr(b)->count; i++) {
      ValToArr(res)->items[ValToArr(a)->count + i] =
          ValCopy(ValToArr(b)->items[i]);
    }
    PUSH(res);
    ValFree(&a);
    ValFree(&b);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "contains") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: contains() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue val = POP();
    AKSValue arr = POP();
    if (ValKind(arr) != VALARR) {
      fprintf(stderr,
              "Runtime error: contains() first argument must be an array\n");
      ValFree(&val);
      ValFree(&arr);
      return -1;
    }
    int found = 0;
    for (int i = 0; i < ValToArr(arr)->count; i++) {
      AKSValue eq = ValEq(ValToArr(arr)->items[i], val);
      if (ValToBool(eq)) {
        found = 1;
        break;
      }
    }
    PUSH(ValBool(found));
    ValFree(&val);
    ValFree(&arr);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "keys") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: keys() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue objval = POP();
    if (ValKind(objval) != VALSTRUCT) {
      fprintf(stderr, "Runtime error: keys() argument must be a struct\n");
      ValFree(&objval);
      return -1;
    }
    AKSValue arrval = ValArr(ValToObj(objval)->fieldcount);
    ValToArr(arrval)->count = ValToObj(objval)->fieldcount;
    for (int i = 0; i < ValToObj(objval)->fieldcount; i++) {
      ValToArr(arrval)->items[i] = ValStr(ValToObj(objval)->fieldnames[i]);
    }
    PUSH(arrval);
    ValFree(&objval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "values") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: values() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue objval = POP();
    if (ValKind(objval) != VALSTRUCT) {
      fprintf(stderr, "Runtime error: values() argument must be a struct\n");
      ValFree(&objval);
      return -1;
    }
    AKSValue arrval = ValArr(ValToObj(objval)->fieldcount);
    ValToArr(arrval)->count = ValToObj(objval)->fieldcount;
    for (int i = 0; i < ValToObj(objval)->fieldcount; i++) {
      ValToArr(arrval)->items[i] = ValCopy(ValToObj(objval)->fieldvals[i]);
    }
    PUSH(arrval);
    ValFree(&objval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "JsonParse") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: JsonParse() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: JsonParse() argument must be a string\n");
      ValFree(&arg);
      return -1;
    }
    const char *ptr = ValToStrPtr(arg)->data;
    int errorflag = 0;
    AKSValue res = ParseJSONVal(&ptr, &errorflag);
    if (errorflag) {
      ValFree(&res);
      PUSH(ValNull());
    } else {
      PUSH(res);
    }
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "JsonStringify") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: JsonStringify() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    int is_sec = AksValHasSecret(arg, 0);
    size_t cap = 256;
    size_t len = 0;
    char *buf = malloc(cap);
    StrIfyVal(arg, &buf, &len, &cap);
    buf[len] = '\0';
    PUSH(is_sec ? ValSecretStrLen(buf, (int)len) : ValStrLen(buf, (int)len));
    if (is_sec && len > 0)
      AksCryptoSecureZero(buf, len);
    free(buf);
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "JsonParseStream") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: JsonParseStream() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      ValFree(&arg);
      PUSH(ValArr(0));
      *stacktopptr = stacktop;
      return 1;
    }
    const char *ptr = ValToStrPtr(arg)->data;
    AKSValue res_arr = ValArr(0);
    int errorflag = 0;
    while (*ptr) {
      while (*ptr == ' ' || *ptr == '\t' || *ptr == '\r' || *ptr == '\n')
        ptr++;
      if (*ptr == '\0')
        break;
      AKSValue parsed = ParseJSONVal(&ptr, &errorflag);
      if (errorflag) {
        ValFree(&parsed);
        break;
      }
      AKSArray *a = ValToArr(res_arr);
      if (a->count >= a->capacity) {
        a->capacity = a->capacity == 0 ? 4 : a->capacity * 2;
        a->items = realloc(a->items, a->capacity * sizeof(AKSValue));
      }
      a->items[a->count++] = parsed;
    }
    PUSH(res_arr);
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CborEncode") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: CborEncode() expects 1 argument, got %d\n", argc);
      return -1;
    }
    AKSValue arg = POP();
    size_t cap = 256;
    size_t len = 0;
    char *buf = malloc(cap);
    CBOREncodeVal(arg, &buf, &len, &cap);
    PUSH(ValStrLen(buf, (int)len));
    free(buf);
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CborDecode") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: CborDecode() expects 1 argument, got %d\n", argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      ValFree(&arg);
      PUSH(ValNull());
      *stacktopptr = stacktop;
      return 1;
    }
    const uint8_t *ptr = (const uint8_t *)ValToStrPtr(arg)->data;
    int errorflag = 0;
    AKSValue res = CBORDecodeVal(&ptr, ptr + ValToStrPtr(arg)->len, &errorflag);
    if (errorflag) {
      ValFree(&res);
      PUSH(ValNull());
    } else {
      PUSH(res);
    }
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MessagePackEncode") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: MessagePackEncode() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    size_t cap = 256;
    size_t len = 0;
    char *buf = malloc(cap);
    MsgpackEncodeVal(arg, &buf, &len, &cap);
    PUSH(ValStrLen(buf, (int)len));
    free(buf);
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MessagePackDecode") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: MessagePackDecode() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      ValFree(&arg);
      PUSH(ValNull());
      *stacktopptr = stacktop;
      return 1;
    }
    const uint8_t *ptr = (const uint8_t *)ValToStrPtr(arg)->data;
    int errorflag = 0;
    AKSValue res =
        MsgpackDecodeVal(&ptr, ptr + ValToStrPtr(arg)->len, &errorflag);
    if (errorflag) {
      ValFree(&res);
      PUSH(ValNull());
    } else {
      PUSH(res);
    }
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CsvParse") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: CsvParse() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      ValFree(&arg);
      PUSH(ValArr(0));
      *stacktopptr = stacktop;
      return 1;
    }
    AKSValue res = ParseCSVStr(ValToStrPtr(arg)->data);
    PUSH(res);
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CsvStringify") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: CsvStringify() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    char *csv = StringifyCSV(arg);
    PUSH(ValStr(csv));
    free(csv);
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "TomlParse") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: TomlParse() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      ValFree(&arg);
      PUSH(ValNull());
      *stacktopptr = stacktop;
      return 1;
    }
    AKSValue res = ParseTOMLStr(ValToStrPtr(arg)->data);
    PUSH(res);
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "TomlStringify") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: TomlStringify() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    char *toml = StringifyTOML(arg);
    PUSH(ValStr(toml));
    free(toml);
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "XmlParse") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: XmlParse() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      ValFree(&arg);
      PUSH(ValNull());
      *stacktopptr = stacktop;
      return 1;
    }
    AKSValue res = ParseXMLStr(ValToStrPtr(arg)->data);
    PUSH(res);
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "XmlStringify") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: XmlStringify() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    char *xml = StringifyXML(arg);
    PUSH(ValStr(xml));
    free(xml);
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProtobufEncodeObj") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: ProtobufEncodeObj() expects 2 arguments, got %d\n",
          argc);
      return -1;
    }
    AKSValue mapping = POP();
    AKSValue obj = POP();
    size_t b_len = 0;
    char *bytes = ProtobufEncodeObjFunc(obj, mapping, &b_len);
    PUSH(ValStrLen(bytes, (int)b_len));
    free(bytes);
    ValFree(&obj);
    ValFree(&mapping);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProtobufDecodeObj") == 0) {
    if (argc != 3) {
      fprintf(
          stderr,
          "Runtime error: ProtobufDecodeObj() expects 3 arguments, got %d\n",
          argc);
      return -1;
    }
    AKSValue typename_val = POP();
    AKSValue mapping = POP();
    AKSValue bytes_val = POP();
    if (ValKind(bytes_val) != VALSTR || ValKind(typename_val) != VALSTR) {
      ValFree(&bytes_val);
      ValFree(&mapping);
      ValFree(&typename_val);
      PUSH(ValNull());
      *stacktopptr = stacktop;
      return 1;
    }
    AKSValue res = ProtobufDecodeObjFunc(ValToStrPtr(bytes_val)->data,
                                         ValToStrPtr(bytes_val)->len, mapping,
                                         ValToStrPtr(typename_val)->data);
    PUSH(res);
    ValFree(&bytes_val);
    ValFree(&mapping);
    ValFree(&typename_val);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Utf8ToChars") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: Utf8ToChars() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      ValFree(&arg);
      PUSH(ValArr(0));
      *stacktopptr = stacktop;
      return 1;
    }
    const char *str = ValToStrPtr(arg)->data;
    int len = (int)strlen(str);
    int pos = 0;
    AKSValue res_arr = ValArr(0);
    while (pos < len) {
      int consumed = 0;
      Utf8NextCodepoint((const uint8_t *)str + pos, len - pos, &consumed);
      if (consumed <= 0)
        break;
      char *ch = malloc(consumed + 1);
      memcpy(ch, str + pos, consumed);
      ch[consumed] = '\0';
      AKSArray *a = ValToArr(res_arr);
      if (a->count >= a->capacity) {
        a->capacity = a->capacity == 0 ? 4 : a->capacity * 2;
        a->items = realloc(a->items, a->capacity * sizeof(AKSValue));
      }
      a->items[a->count++] = ValStr(ch);
      free(ch);
      pos += consumed;
    }
    PUSH(res_arr);
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "RegexMatch") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: RegexMatch() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue str_val = POP();
    AKSValue pat_val = POP();
    if (ValKind(pat_val) != VALSTR || ValKind(str_val) != VALSTR) {
      ValFree(&pat_val);
      ValFree(&str_val);
      PUSH(ValBool(0));
      *stacktopptr = stacktop;
      return 1;
    }
    ReProg prog = CompileRegex(ValToStrPtr(pat_val)->data);
    int input_len = 0;
    int *input = StrToCodepoints(ValToStrPtr(str_val)->data, &input_len);
    int saves[64];
    memset(saves, -1, sizeof(saves));
    int match = MatchNFA(prog.insts, 0, input, input_len, 0, saves,
                         2 * (prog.save_count + 1));
    int full_match = match && (saves[0] == 0 && saves[1] == input_len);
    PUSH(ValBool(full_match));
    free(input);
    FreeRegex(&prog);
    ValFree(&pat_val);
    ValFree(&str_val);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "RegexSearch") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: RegexSearch() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue str_val = POP();
    AKSValue pat_val = POP();
    if (ValKind(pat_val) != VALSTR || ValKind(str_val) != VALSTR) {
      ValFree(&pat_val);
      ValFree(&str_val);
      PUSH(ValNull());
      *stacktopptr = stacktop;
      return 1;
    }
    ReProg prog = CompileRegex(ValToStrPtr(pat_val)->data);
    int input_len = 0;
    int *input = StrToCodepoints(ValToStrPtr(str_val)->data, &input_len);
    int saves[64];
    int match = 0;
    int match_start = -1;
    int match_end = -1;
    for (int i = 0; i <= input_len; i++) {
      memset(saves, -1, sizeof(saves));
      if (MatchNFA(prog.insts, 0, input, input_len, i, saves,
                   2 * (prog.save_count + 1))) {
        match = 1;
        match_start = saves[0];
        match_end = saves[1];
        break;
      }
    }
    if (match) {
      int is_sec = ValToStrPtr(str_val)->is_secret;
      AKSValue res_arr = ValArr(0);
      AKSArray *a = ValToArr(res_arr);
      char *full_match_str =
          CodepointsToStr(input + match_start, match_end - match_start);
      a->items = realloc(a->items, (a->count + 1) * sizeof(AKSValue));
      a->items[a->count++] = AksDerivedStr(full_match_str, is_sec);
      if (is_sec && full_match_str)
        AksCryptoSecureZero(full_match_str, strlen(full_match_str));
      free(full_match_str);
      for (int g = 1; g <= prog.save_count; g++) {
        int start_idx = saves[2 * g];
        int end_idx = saves[2 * g + 1];
        if (start_idx >= 0 && end_idx >= start_idx) {
          char *sub = CodepointsToStr(input + start_idx, end_idx - start_idx);
          a->items = realloc(a->items, (a->count + 1) * sizeof(AKSValue));
          a->items[a->count++] = AksDerivedStr(sub, is_sec);
          if (is_sec && sub)
            AksCryptoSecureZero(sub, strlen(sub));
          free(sub);
        } else {
          a->items = realloc(a->items, (a->count + 1) * sizeof(AKSValue));
          a->items[a->count++] = ValNull();
        }
      }
      PUSH(res_arr);
    } else {
      PUSH(ValNull());
    }
    if (ValToStrPtr(str_val)->is_secret && input && input_len > 0)
      AksCryptoSecureZero(input, (size_t)input_len * sizeof(int));
    free(input);
    FreeRegex(&prog);
    ValFree(&pat_val);
    ValFree(&str_val);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "RegexReplace") == 0) {
    if (argc != 3) {
      fprintf(stderr,
              "Runtime error: RegexReplace() expects 3 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue rep_val = POP();
    AKSValue str_val = POP();
    AKSValue pat_val = POP();
    if (ValKind(pat_val) != VALSTR || ValKind(str_val) != VALSTR ||
        ValKind(rep_val) != VALSTR) {
      ValFree(&pat_val);
      ValFree(&str_val);
      ValFree(&rep_val);
      PUSH(ValStr(""));
      *stacktopptr = stacktop;
      return 1;
    }
    ReProg prog = CompileRegex(ValToStrPtr(pat_val)->data);
    int input_len = 0;
    int *input = StrToCodepoints(ValToStrPtr(str_val)->data, &input_len);
    int saves[64];
    int out_cap = input_len + 16;
    int out_count = 0;
    int *out_cps = malloc(out_cap * sizeof(int));
    int idx = 0;
    while (idx <= input_len) {
      memset(saves, -1, sizeof(saves));
      if (idx < input_len && MatchNFA(prog.insts, 0, input, input_len, idx,
                                      saves, 2 * (prog.save_count + 1))) {
        int match_start = saves[0];
        int match_end = saves[1];
        int rep_len = 0;
        int *rep_cps = StrToCodepoints(ValToStrPtr(rep_val)->data, &rep_len);
        while (out_count + rep_len >= out_cap) {
          out_cap *= 2;
          out_cps = realloc(out_cps, out_cap * sizeof(int));
        }
        memcpy(out_cps + out_count, rep_cps, rep_len * sizeof(int));
        out_count += rep_len;
        free(rep_cps);
        idx = match_end;
        if (match_start == match_end) {
          if (idx < input_len) {
            if (out_count >= out_cap) {
              out_cap *= 2;
              out_cps = realloc(out_cps, out_cap * sizeof(int));
            }
            out_cps[out_count++] = input[idx];
            idx++;
          } else {
            break;
          }
        }
      } else {
        if (idx < input_len) {
          if (out_count >= out_cap) {
            out_cap *= 2;
            out_cps = realloc(out_cps, out_cap * sizeof(int));
          }
          out_cps[out_count++] = input[idx];
        }
        idx++;
      }
    }
    int is_sec = (ValToStrPtr(str_val)->is_secret || ValToStrPtr(rep_val)->is_secret);
    char *res_str = CodepointsToStr(out_cps, out_count);
    PUSH(AksDerivedStr(res_str, is_sec));
    if (is_sec && res_str)
      AksCryptoSecureZero(res_str, strlen(res_str));
    free(res_str);
    if (is_sec && out_cps && out_count > 0)
      AksCryptoSecureZero(out_cps, (size_t)out_count * sizeof(int));
    free(out_cps);
    if (is_sec && input && input_len > 0)
      AksCryptoSecureZero(input, (size_t)input_len * sizeof(int));
    free(input);
    FreeRegex(&prog);
    ValFree(&pat_val);
    ValFree(&str_val);
    ValFree(&rep_val);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "UnicodeNormalize") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: UnicodeNormalize() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue form_val = POP();
    AKSValue str_val = POP();
    if (ValKind(str_val) != VALSTR || ValKind(form_val) != VALSTR) {
      ValFree(&str_val);
      ValFree(&form_val);
      PUSH(ValStr(""));
      *stacktopptr = stacktop;
      return 1;
    }
    int is_sec = ValToStrPtr(str_val)->is_secret;
    char *norm = UnicodeNormalizeFunc(ValToStrPtr(str_val)->data,
                                      ValToStrPtr(form_val)->data);
    PUSH(AksDerivedStr(norm, is_sec));
    if (is_sec && norm)
      AksCryptoSecureZero(norm, strlen(norm));
    free(norm);
    ValFree(&str_val);
    ValFree(&form_val);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "LocaleCompare") == 0) {
    if (argc != 3) {
      fprintf(stderr,
              "Runtime error: LocaleCompare() expects 3 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue loc_val = POP();
    AKSValue str2_val = POP();
    AKSValue str1_val = POP();
    if (ValKind(str1_val) != VALSTR || ValKind(str2_val) != VALSTR) {
      ValFree(&str1_val);
      ValFree(&str2_val);
      ValFree(&loc_val);
      PUSH(ValInt(0));
      *stacktopptr = stacktop;
      return 1;
    }
    const char *loc =
        (ValKind(loc_val) == VALSTR) ? ValToStrPtr(loc_val)->data : "";
    int res = LocaleCompareFunc(ValToStrPtr(str1_val)->data,
                                ValToStrPtr(str2_val)->data, loc);
    PUSH(ValInt(res));
    ValFree(&str1_val);
    ValFree(&str2_val);
    ValFree(&loc_val);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemCompare") == 0) {
    if (argc < 3)
      return -1;
    size_t count = (size_t)ValToInt(POP());
    uintptr_t addr2 = (uintptr_t)ValToInt(POP());
    uintptr_t addr1 = (uintptr_t)ValToInt(POP());
    int res = 0;
    if (count > 0 && addr1 && addr2) {
      int r = memcmp((const void *)addr1, (const void *)addr2, count);
      res = r < 0 ? -1 : (r > 0 ? 1 : 0);
    }
    PUSH(ValInt(res));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemCopy") == 0) {
    if (argc < 3)
      return -1;
    size_t count = (size_t)ValToInt(POP());
    uintptr_t src_addr = (uintptr_t)ValToInt(POP());
    uintptr_t dst_addr = (uintptr_t)ValToInt(POP());
    if (count > 0 && dst_addr && src_addr) {
      memcpy((void *)dst_addr, (const void *)src_addr, count);
    }
    PUSH(ValInt((int64_t)dst_addr));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemSet") == 0) {
    if (argc < 3)
      return -1;
    size_t count = (size_t)ValToInt(POP());
    uint8_t byte_val = (uint8_t)ValToInt(POP());
    uintptr_t dst_addr = (uintptr_t)ValToInt(POP());
    if (count > 0 && dst_addr) {
      memset((void *)dst_addr, byte_val, count);
    }
    PUSH(ValInt((int64_t)dst_addr));
    *stacktopptr = stacktop;
    return 1;
  }


#undef PUSH
#undef POP
  return 0;
}
