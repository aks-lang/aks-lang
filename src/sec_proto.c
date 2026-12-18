// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "sec_proto.h"
#include "cap_sandbox.h"
#include "sec_workbench.h"
#include "opcode.h"
#include "vm_stdlib.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define POP() (*--(*stacktopptr))
#define PUSH(v) do { *((*stacktopptr)++) = (v); } while (0)

static void SetFieldStr(AKSStruct *s, const char *k, const char *v) {
  AKSValue fv = ValStr(v ? v : "");
  AksStructAppendField(s, k, fv);
}

static void SetFieldStrLen(AKSStruct *s, const char *k, const char *v, size_t n) {
  AKSValue fv = ValStrLen(v ? v : "", (int)n);
  AksStructAppendField(s, k, fv);
}

static int ProtoReadBytesArg(AKSValue v, const uint8_t **out_ptr, size_t *out_len,
                             uint8_t **out_owned) {
  *out_ptr = NULL; *out_len = 0; *out_owned = NULL;
  if (ValKind(v) == VALSTR && ValToStrPtr(v)) {
    AKSString *s = ValToStrPtr(v);
    *out_ptr = (const uint8_t *)s->data;
    *out_len = (size_t)s->len;
    return 1;
  }
  if (ValKind(v) == VALARR && ValToArr(v)) {
    AKSArray *a = ValToArr(v);
    size_t n = (size_t)(a->count > 0 ? a->count : 0);
    uint8_t *b = (uint8_t *)malloc(n > 0 ? n : 1u);
    if (!b) return 0;
    for (size_t i = 0; i < n; i++) b[i] = (uint8_t)(ValToInt(a->items[i]) & 0xFF);
    *out_ptr = b; *out_len = n; *out_owned = b;
    return 1;
  }
  return 0;
}

static void EnsureWsaOnce(void) {
#ifdef _WIN32
  static int wsa_init = 0;
  if (!wsa_init) {
    WSADATA wd;
    if (WSAStartup(MAKEWORD(2, 2), &wd) == 0) wsa_init = 1;
  }
#endif
}

static int SetSocketNonBlock(SOCKET s, int nb) {
#ifdef _WIN32
  u_long mode = nb ? 1UL : 0UL;
  return ioctlsocket(s, FIONBIO, &mode) == 0;
#else
  int flags = fcntl(s, F_GETFL, 0);
  if (flags < 0) return 0;
  if (nb) flags |= O_NONBLOCK; else flags &= ~O_NONBLOCK;
  return fcntl(s, F_SETFL, flags) == 0;
#endif
}

static void SetSocketTimeouts(SOCKET s, int timeout_ms) {
  if (timeout_ms <= 0) timeout_ms = 3000;
#ifdef _WIN32
  DWORD tv = (DWORD)timeout_ms;
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
#else
  struct timeval tv;
  tv.tv_sec = timeout_ms / 1000;
  tv.tv_usec = (timeout_ms % 1000) * 1000;
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
#endif
}

static SOCKET ConnectTcpTimeout(const char *host, int port, int timeout_ms, char *err, size_t ecap) {
  EnsureWsaOnce();
  if (timeout_ms <= 0) timeout_ms = 3000;
  char portbuf[16];
  snprintf(portbuf, sizeof(portbuf), "%d", port);
  struct addrinfo hints, *res = NULL;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(host, portbuf, &hints, &res) != 0 || !res) {
    snprintf(err, ecap, "DNS resolution failed for '%s'", host);
    return INVALID_SOCKET;
  }

  SOCKET sock = INVALID_SOCKET;
  for (struct addrinfo *rp = res; rp; rp = rp->ai_next) {
    SOCKET s = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
    if (s == INVALID_SOCKET) continue;
    SetSocketNonBlock(s, 1);
    int rc = connect(s, rp->ai_addr, (int)rp->ai_addrlen);
    if (rc == 0) {
      SetSocketNonBlock(s, 0);
      SetSocketTimeouts(s, timeout_ms);
      sock = s;
      break;
    }
#ifdef _WIN32
    int in_prog = (WSAGetLastError() == WSAEWOULDBLOCK || WSAGetLastError() == WSAEINPROGRESS);
#else
    int in_prog = (errno == EINPROGRESS);
#endif
    if (in_prog) {
#ifndef _WIN32
      int sel = ((int)s >= 0 && (int)s < FD_SETSIZE) ? 0 : -1;
#else
      int sel = 0;
#endif
      if (sel == 0) {
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(s, &wfds);
        struct timeval tv;
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        sel = select((int)s + 1, NULL, &wfds, NULL, &tv);
      }
      if (sel > 0) {
        int soerr = 0;
        socklen_t slen = (socklen_t)sizeof(soerr);
        if (getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&soerr, &slen) == 0 && soerr == 0) {
          SetSocketNonBlock(s, 0);
          SetSocketTimeouts(s, timeout_ms);
          sock = s;
          break;
        }
      }
    }
    closesocket(s);
  }
  freeaddrinfo(res);
  if (sock == INVALID_SOCKET && err[0] == '\0') {
    snprintf(err, ecap, "TCP connect failed to %s:%d", host, port);
  }
  return sock;
}

static int ProtoStrContainsCase(const char *hay, const char *needle) {
  if (!hay || !needle || !*needle) return 0;
  size_t nlen = strlen(needle);
  for (const char *p = hay; *p; p++) {
    size_t i = 0;
    while (i < nlen && p[i] &&
           tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
      i++;
    }
    if (i == nlen) return 1;
  }
  return 0;
}

static int IsWeakCipherName(const char *cip) {
  if (!cip || !*cip) return 0;
  return ProtoStrContainsCase(cip, "RC4") || ProtoStrContainsCase(cip, "DES") ||
         ProtoStrContainsCase(cip, "NULL") || ProtoStrContainsCase(cip, "EXPORT") ||
         ProtoStrContainsCase(cip, "MD5") || ProtoStrContainsCase(cip, "ANON");
}

static int ParseHttpStatusFromRaw(const char *buf, size_t len) {
  if (!buf || len < 12 || memcmp(buf, "HTTP/", 5) != 0) return 0;
  const char *sp = (const char *)memchr(buf, ' ', len < 32 ? len : 32);
  if (!sp) return 0;
  return atoi(sp + 1);
}

static AKSValue DoHttpSendRaw(const char *host, int port, int use_tls,
                              const uint8_t *raw, size_t rlen, int timeout_ms) {
  AKSValue sv = ValStruct("HttpRawResponse");
  AKSStruct *s = ValToObj(sv);
  char err[192] = {0};
  int sent_total = 0;
  int status = 0;
  size_t cap = 4096, rcv_len = 0;
  uint8_t *rcv = (uint8_t *)malloc(cap);
  if (!rcv) {
    SetFieldStr(s, "error", "out of memory");
    AksStructAppendField(s, "ok", ValBool(0));
    AksStructAppendField(s, "status", ValInt(0));
    AksStructAppendField(s, "bytes_sent", ValInt(0));
    SetFieldStr(s, "raw", "");
    return sv;
  }

  SOCKET sock = ConnectTcpTimeout(host, port, timeout_ms, err, sizeof(err));
  int ok = 0;
  if (sock != INVALID_SOCKET) {
    if (use_tls) {
      int tls_id = CreateTLSContext(sock, 0);
      if (tls_id < 0 || PerformTLSHandshake(tls_id, host) < 0) {
        snprintf(err, sizeof(err), "TLS handshake failed for %s:%d", host, port);
        if (tls_id >= 0) TLSCloseContext(tls_id);
        closesocket(sock);
      } else {
        int off = 0;
        while (off < (int)rlen) {
          int w = TLSSendData(tls_id, (const char *)(raw + off), (int)rlen - off);
          if (w <= 0) break;
          off += w;
        }
        sent_total = off;
        for (;;) {
          if (rcv_len + 4096u > cap) {
            if (cap >= 4u * 1024u * 1024u) break;
            uint8_t *nr = (uint8_t *)realloc(rcv, cap * 2u);
            if (!nr) break;
            rcv = nr; cap *= 2u;
          }
          int nr = TLSRecvData(tls_id, (char *)(rcv + rcv_len), (int)(cap - rcv_len));
          if (nr <= 0) break;
          rcv_len += (size_t)nr;
        }
        ok = (sent_total == (int)rlen);
        TLSCloseContext(tls_id);
        closesocket(sock);
      }
    } else {
      size_t off = 0;
      while (off < rlen) {
        int w = send(sock, (const char *)(raw + off), (int)(rlen - off), 0);
        if (w <= 0) break;
        off += (size_t)w;
      }
      sent_total = (int)off;
      for (;;) {
        if (rcv_len + 4096u > cap) {
          if (cap >= 4u * 1024u * 1024u) break;
          uint8_t *nr = (uint8_t *)realloc(rcv, cap * 2u);
          if (!nr) break;
          rcv = nr; cap *= 2u;
        }
        int nr = recv(sock, (char *)(rcv + rcv_len), (int)(cap - rcv_len), 0);
        if (nr <= 0) break;
        rcv_len += (size_t)nr;
      }
      ok = (sent_total == (int)rlen);
      closesocket(sock);
    }
  }
  status = ParseHttpStatusFromRaw((const char *)rcv, rcv_len);
  AksStructAppendField(s, "ok", ValBool(ok));
  AksStructAppendField(s, "status", ValInt((int64_t)status));
  AksStructAppendField(s, "bytes_sent", ValInt((int64_t)sent_total));
  SetFieldStrLen(s, "raw", (const char *)rcv, rcv_len);
  SetFieldStr(s, "error", err);
  free(rcv);
  return sv;
}

static int ParseCidrV4(const char *s, uint32_t *out_ip, int *out_prefix) {
  if (!s || !*s) return 0;
  char buf[64];
  snprintf(buf, sizeof(buf), "%s", s);
  char *slash = strchr(buf, '/');
  int pfx = 32;
  if (slash) {
    *slash++ = '\0';
    if (!*slash) return 0;
    for (const char *q = slash; *q; q++) if (!isdigit((unsigned char)*q)) return 0;
    pfx = atoi(slash);
    if (pfx < 0 || pfx > 32) return 0;
  }
  unsigned int a = 0, b = 0, c = 0, d = 0;
  char tail = 0;
  if (sscanf(buf, "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) != 4) return 0;
  if (a > 255u || b > 255u || c > 255u || d > 255u) return 0;
  *out_ip = (a << 24) | (b << 16) | (c << 8) | d;
  *out_prefix = pfx;
  return 1;
}

static AKSValue ExpandCidrHosts(const char *cidr) {
  AKSValue arrv = ValArr(8);
  AKSArray *arr = ValToArr(arrv);
  uint32_t ip = 0; int pfx = 32;
  if (!ParseCidrV4(cidr, &ip, &pfx)) return arrv;
  uint32_t mask = (pfx == 0) ? 0u : (0xFFFFFFFFu << (32 - pfx));
  uint32_t net = ip & mask;
  uint64_t total = (uint64_t)(1ULL << (32 - pfx));
  if (total > 65536ULL) total = 65536ULL;
  uint64_t start = (pfx <= 30) ? 1ULL : 0ULL;
  uint64_t end = (pfx <= 30 && total >= 2ULL) ? (total - 1ULL) : total;
  for (uint64_t i = start; i < end && arr->count < 65536; i++) {
    uint32_t h = net | (uint32_t)i;
    char ipstr[24];
    snprintf(ipstr, sizeof(ipstr), "%u.%u.%u.%u",
             (h >> 24) & 0xFFu, (h >> 16) & 0xFFu, (h >> 8) & 0xFFu, h & 0xFFu);
    if (arr->count >= arr->capacity) AksArrayEnsureCapacity(arr, arr->count + 1);
    arr->items[arr->count++] = ValStr(ipstr);
  }
  return arrv;
}

static AKSValue DoTlsAuditHost(const char *host, int port, int timeout_ms) {
  AKSValue sv = ValStruct("TlsAudit");
  AKSStruct *s = ValToObj(sv);
  char err[192] = {0}, cip[128] = {0};
  int ok = 0, verified = 0;
  AKSValue x = ValNull();
  SOCKET sock = ConnectTcpTimeout(host, port, timeout_ms, err, sizeof(err));
  if (sock != INVALID_SOCKET) {
    int tls_id = CreateTLSContext(sock, 0);
    if (tls_id < 0 || PerformTLSHandshake(tls_id, host) < 0) {
      snprintf(err, sizeof(err), "TLS handshake failed for %s:%d", host, port);
    } else {
      uint8_t *der = NULL; size_t der_len = 0;
      ok = AksGetTlsCertInfo(tls_id, cip, sizeof(cip), &verified, &der, &der_len);
      if (der && der_len > 0) {
        x = AksSecParseX509Buffer(der, der_len);
        free(der);
      }
    }
    if (tls_id >= 0) TLSCloseContext(tls_id);
    closesocket(sock);
  }

  const char *sub = "", *iss = "", *san = "", *na = "", *ser = "";
  if (ValKind(x) == VALSTRUCT && ValToObj(x)) {
    AKSStruct *xs = ValToObj(x);
    for (int i = 0; i < xs->fieldcount; i++) {
      if (ValKind(xs->fieldvals[i]) == VALSTR && ValToStrPtr(xs->fieldvals[i])) {
        const char *fv = ValToStrPtr(xs->fieldvals[i])->data;
        if (strcmp(xs->fieldnames[i], "subject") == 0) sub = fv;
        else if (strcmp(xs->fieldnames[i], "issuer") == 0) iss = fv;
        else if (strcmp(xs->fieldnames[i], "san") == 0) san = fv;
        else if (strcmp(xs->fieldnames[i], "not_after") == 0) na = fv;
        else if (strcmp(xs->fieldnames[i], "serial_hex") == 0) ser = fv;
      }
    }
  }
  AksStructAppendField(s, "ok", ValBool(ok));
  SetFieldStr(s, "host", host);
  AksStructAppendField(s, "port", ValInt((int64_t)port));
  SetFieldStr(s, "cipher", cip);
  AksStructAppendField(s, "weak_cipher", ValBool(IsWeakCipherName(cip)));
  AksStructAppendField(s, "verified", ValBool(verified));
  SetFieldStr(s, "subject", sub);
  SetFieldStr(s, "issuer", iss);
  SetFieldStr(s, "san", san);
  SetFieldStr(s, "serial_hex", ser);
  SetFieldStr(s, "not_after", na);
  SetFieldStr(s, "error", err);
  if (ValKind(x) != VALNULL) ValFree(&x);
  return sv;
}

void AksFuzzSeedAdd(AksFuzzSeed **arr, int *count, int *cap,
                    const uint8_t *data, size_t len) {
  if (!arr || !count || !cap) return;
  for (int i = 0; i < *count; i++) {
    if ((*arr)[i].len == len && (len == 0 || memcmp((*arr)[i].data, data, len) == 0)) return;
  }
  if (*count >= *cap) {
    int nc = (*cap == 0) ? 32 : (*cap * 2);
    AksFuzzSeed *na = (AksFuzzSeed *)realloc(*arr, (size_t)nc * sizeof(AksFuzzSeed));
    if (!na) return;
    *arr = na; *cap = nc;
  }
  uint8_t *cp_b = (uint8_t *)malloc(len > 0 ? len : 1u);
  if (!cp_b) return;
  if (len > 0) memcpy(cp_b, data, len);
  (*arr)[*count].data = cp_b;
  (*arr)[*count].len = len;
  (*count)++;
}

void AksFuzzExtractConstants(VM *vm, int start_fn, AksFuzzSeed **dict,
                             int *dcount, int *dcap) {
  if (!vm || !dict || !dcount || !dcap) return;
  for (int si = 0; si < vm->strcount && *dcount < 256; si++) {
    const char *s = vm->strpool ? vm->strpool[si] : NULL;
    if (!s) continue;
    size_t slen = strlen(s);
    if (slen >= 2 && slen <= 64 && strncmp(s, "Sec", 3) != 0 && !strchr(s, ' ')) {
      AksFuzzSeedAdd(dict, dcount, dcap, (const uint8_t *)s, slen);
    }
  }
  for (int fi = start_fn; fi < vm->fncount && *dcount < 256; fi++) {
    FnProto *fn = vm->fns[fi];
    if (!fn || !fn->chunk.code || fn->chunk.count <= 0) continue;
    for (int ip = 0; ip + 9 <= fn->chunk.count && *dcount < 256; ip++) {
      if (fn->chunk.code[ip] == OPPUSHINT) {
        uint64_t uv = 0;
        for (int b = 0; b < 8; b++) uv = (uv << 8) | fn->chunk.code[ip + 1 + b];
        int64_t iv = (int64_t)uv;
        if (iv >= 32 && iv <= 126) {
          uint8_t b1 = (uint8_t)iv;
          AksFuzzSeedAdd(dict, dcount, dcap, &b1, 1);
        } else if (iv > 0xFFFF && iv <= 0xFFFFFFFFLL) {
          uint8_t b4[4];
          b4[0] = (uint8_t)(iv & 0xFF); b4[1] = (uint8_t)((iv >> 8) & 0xFF);
          b4[2] = (uint8_t)((iv >> 16) & 0xFF); b4[3] = (uint8_t)((iv >> 24) & 0xFF);
          AksFuzzSeedAdd(dict, dcount, dcap, b4, 4);
        }
        ip += 8;
      }
    }
  }
}

size_t AksFuzzMutateWithMode(const char *mode, const AksFuzzSeed *corpus,
                             int ccount, const AksFuzzSeed *dict, int dcount,
                             uint8_t *out, size_t max_len) {
  if (mode && strcmp(mode, "http") == 0 && (rand() % 4) == 0 && max_len >= 64) {
    static const char *kMethods[] = {"GET", "POST", "PUT", "HEAD", "OPTIONS", "TRACE"};
    static const char *kPaths[] = {"/", "/admin", "/../etc/passwd", "/api/v1?x=%00", "//host"};
    static const char *kHdrs[] = {"Transfer-Encoding: chunked\r\n", "Content-Length: -1\r\n",
                                  "X-Forwarded-For: 127.0.0.1\r\n", "Host: evil.local\r\n"};
    int n = snprintf((char *)out, max_len, "%s %s HTTP/1.1\r\nHost: localhost\r\n%s\r\n",
                     kMethods[rand() % 6], kPaths[rand() % 5], kHdrs[rand() % 4]);
    return n > 0 ? (size_t)n : 0;
  }
  if (mode && strcmp(mode, "json") == 0 && (rand() % 4) == 0 && max_len >= 64) {
    static const char *kJson[] = {
      "{\"id\":0,\"role\":\"admin\"}", "{\"a\":[1,2,3,-1,999999999999]}",
      "{\"k\":\"\\u0000\\n\\\\\",\"n\":null}", "[[[[[]]]]]", "{\"a\":1,\"a\":2}"
    };
    const char *pick = kJson[rand() % 5];
    size_t n = strlen(pick);
    if (n > max_len) n = max_len;
    memcpy(out, pick, n);
    return n;
  }
  if (mode && strcmp(mode, "tlv") == 0 && (rand() % 4) == 0 && max_len >= 16) {
    uint8_t tag = (uint8_t)(rand() % 16);
    size_t pay = (size_t)(rand() % 32);
    if (4 + pay > max_len) pay = max_len - 4;
    int64_t fuzzed_l = (int64_t)pay + (rand() % 8) - 4;
    uint16_t hdr_len = (rand() % 3 == 0) ? (uint16_t)(fuzzed_l < 0 ? 0 : fuzzed_l) : (uint16_t)pay;
    out[0] = tag; out[1] = 0;
    out[2] = (uint8_t)((hdr_len >> 8) & 0xFF); out[3] = (uint8_t)(hdr_len & 0xFF);
    for (size_t k = 0; k < pay; k++) out[4 + k] = (uint8_t)(rand() % 256);
    return 4 + pay;
  }

  const AksFuzzSeed *base = (ccount > 0) ? &corpus[rand() % ccount] : NULL;
  size_t len = (base && base->len <= max_len) ? base->len : 0;
  if (len > 0 && base->data) memcpy(out, base->data, len);
  int rounds = 1 + (rand() % 4);
  for (int r = 0; r < rounds; r++) {
    int op = rand() % 6;
    if (op == 0 && len > 0) {
      size_t p = (size_t)rand() % len;
      out[p] ^= (uint8_t)(1u << (rand() % 8));
    } else if (op == 1 && len > 0) {
      out[(size_t)rand() % len] = (uint8_t)(rand() % 256);
    } else if (op == 2 && len < max_len) {
      size_t p = (len == 0) ? 0 : ((size_t)rand() % (len + 1));
      if (p < len) memmove(out + p + 1, out + p, len - p);
      out[p] = (uint8_t)(rand() % 256);
      len++;
    } else if (op == 3 && len > 1) {
      size_t p = (size_t)rand() % len;
      if (p + 1 < len) memmove(out + p, out + p + 1, len - p - 1);
      len--;
    } else if (op == 4 && dcount > 0) {
      const AksFuzzSeed *tok = &dict[rand() % dcount];
      if (tok->len > 0 && tok->len <= max_len) {
        size_t p = (len == 0) ? 0 : ((size_t)rand() % (len + 1));
        if (p + tok->len > max_len) p = max_len - tok->len;
        memcpy(out + p, tok->data, tok->len);
        if (p + tok->len > len) len = p + tok->len;
      }
    } else if (op == 5 && ccount > 1 && len > 0) {
      const AksFuzzSeed *other = &corpus[rand() % ccount];
      if (other->len > 0) {
        size_t cut = (size_t)rand() % len;
        size_t take = other->len < (max_len - cut) ? other->len : (max_len - cut);
        memcpy(out + cut, other->data, take);
        len = cut + take;
      }
    }
  }
  return len;
}

int ExecuteStdlibSecProto(VM *vm, VMTask *task, const char *name, int argc,
                          AKSValue **stacktopptr) {
  (void)vm;

  if (strcmp(name, "NetCidrHosts") == 0 && argc == 1) {
    AKSValue cv = POP();
    const char *cidr = (ValKind(cv) == VALSTR && ValToStrPtr(cv)) ? ValToStrPtr(cv)->data : "";
    AKSValue res = ExpandCidrHosts(cidr);
    ValFree(&cv);
    PUSH(res);
    return 1;
  }

  if (strcmp(name, "HttpSendRaw") == 0 && (argc == 4 || argc == 5)) {
    int timeout_ms = 3000;
    if (argc == 5) { AKSValue tv = POP(); timeout_ms = (int)ValToInt(tv); ValFree(&tv); }
    AKSValue rv = POP(), tlsv = POP(), pv = POP(), hv = POP();
    const char *host = (ValKind(hv) == VALSTR && ValToStrPtr(hv)) ? ValToStrPtr(hv)->data : "";
    int port = (int)ValToInt(pv);
    int use_tls = ValToBool(tlsv);
    const uint8_t *raw = NULL; size_t rlen = 0; uint8_t *rown = NULL;
    if (!ProtoReadBytesArg(rv, &raw, &rlen, &rown)) {
      ValFree(&rv); ValFree(&tlsv); ValFree(&pv); ValFree(&hv);
      return -1;
    }
    AKSValue res = DoHttpSendRaw(host, port, use_tls, raw, rlen, timeout_ms);
    free(rown);
    ValFree(&rv); ValFree(&tlsv); ValFree(&pv); ValFree(&hv);
    PUSH(res);
    return 1;
  }

  if (strcmp(name, "TlsAuditHost") == 0 && (argc == 2 || argc == 3)) {
    int timeout_ms = 3000;
    if (argc == 3) { AKSValue tv = POP(); timeout_ms = (int)ValToInt(tv); ValFree(&tv); }
    AKSValue pv = POP(), hv = POP();
    const char *host = (ValKind(hv) == VALSTR && ValToStrPtr(hv)) ? ValToStrPtr(hv)->data : "";
    int port = (int)ValToInt(pv);
    AKSValue res = DoTlsAuditHost(host, port, timeout_ms);
    ValFree(&pv); ValFree(&hv);
    PUSH(res);
    return 1;
  }

  if (strcmp(name, "NetBannerScan") == 0 && (argc >= 2 && argc <= 4)) {
    AKSValue probe_v = (argc == 4) ? POP() : ValStr("");
    AKSValue tmo_v = (argc >= 3) ? POP() : ValInt(1000);
    AKSValue ports_v = POP(), hosts_v = POP();
    int timeout_ms = (int)ValToInt(tmo_v);
    if (timeout_ms <= 0) timeout_ms = 500;
    const uint8_t *probe = NULL; size_t plen = 0; uint8_t *pown = NULL;
    ProtoReadBytesArg(probe_v, &probe, &plen, &pown);

    AKSValue out_arr = ValArr(8);
    AKSArray *oa = ValToArr(out_arr);
    AKSArray *ha = (ValKind(hosts_v) == VALARR) ? ValToArr(hosts_v) : NULL;
    AKSArray *pa = (ValKind(ports_v) == VALARR) ? ValToArr(ports_v) : NULL;
    int hc = ha ? ha->count : 1;
    int pc = pa ? pa->count : 1;
    int denied = 0;

    for (int hi = 0; hi < hc && !denied && oa->count < 4096; hi++) {
      AKSValue hitem = ha ? ha->items[hi] : hosts_v;
      const char *host = (ValKind(hitem) == VALSTR && ValToStrPtr(hitem)) ? ValToStrPtr(hitem)->data : "";
      if (!host[0]) continue;
      for (int pi = 0; pi < pc && !denied && oa->count < 4096; pi++) {
        AKSValue pitem = pa ? pa->items[pi] : ports_v;
        int port = (int)ValToInt(pitem);
        if (port <= 0 || port > 65535) continue;
        if (task && (task->cap_enforced || AksCapTraceEnabled())) {
          AKSValue ca[2] = { ValStr(host), ValInt((int64_t)port) };
          int allowed = AksCapCheckCallAndAudit(task, "NetBannerScan", 2, ca);
          ValFree(&ca[0]); ValFree(&ca[1]);
          if (!allowed) { denied = 1; break; }
        }
        char err[128] = {0};
        SOCKET sock = ConnectTcpTimeout(host, port, timeout_ms, err, sizeof(err));
        int is_open = (sock != INVALID_SOCKET);
        char bbuf[512]; size_t blen = 0;
        if (is_open) {
          if (probe && plen > 0) send(sock, (const char *)probe, (int)plen, 0);
          int nr = recv(sock, bbuf, sizeof(bbuf) - 1, 0);
          if (nr > 0) blen = (size_t)nr;
          closesocket(sock);
        }
        AKSValue item = ValStruct("BannerResult");
        AKSStruct *bs = ValToObj(item);
        SetFieldStr(bs, "host", host);
        AksStructAppendField(bs, "port", ValInt((int64_t)port));
        AksStructAppendField(bs, "open", ValBool(is_open));
        SetFieldStrLen(bs, "banner", bbuf, blen);
        if (oa->count >= oa->capacity) AksArrayEnsureCapacity(oa, oa->count + 1);
        oa->items[oa->count++] = item;
      }
    }

    free(pown);
    ValFree(&probe_v); ValFree(&tmo_v); ValFree(&ports_v); ValFree(&hosts_v);
    if (denied) { ValFree(&out_arr); return -1; }
    PUSH(out_arr);
    return 1;
  }

  return 0;
}
