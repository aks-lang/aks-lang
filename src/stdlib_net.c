// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "vm_stdlib.h"
#include "effect_replay.h"
#include "secret_taint.h"
#include "crypto_internal.h"
#include "cap_sandbox.h"
#include <errno.h>
#ifdef _WIN32
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif

static int NetParseDigitsRange(const char *s, const char *end, long lo, long hi, long *out) {
  if (!s || s >= end) return 0;
  long v = 0;
  for (const char *p = s; p < end; p++) {
    if (*p < '0' || *p > '9') return 0;
    v = v * 10 + (*p - '0');
    if (v > hi) return 0;
  }
  if (v < lo || v > hi) return 0;
  if (out) *out = v;
  return 1;
}

static int NetIsForbiddenHeader(const char *h) {
#ifdef _WIN32
  return _stricmp(h, "Host") == 0 || _stricmp(h, "Content-Length") == 0 ||
         _stricmp(h, "Transfer-Encoding") == 0 || _stricmp(h, "Connection") == 0;
#else
  return strcasecmp(h, "Host") == 0 || strcasecmp(h, "Content-Length") == 0 ||
         strcasecmp(h, "Transfer-Encoding") == 0 || strcasecmp(h, "Connection") == 0;
#endif
}

static int NetIsSafeHostname(const char *s, size_t len) {
  if (!s || len == 0 || len > 253) return 0;
  if (s[0] == '.' || s[len - 1] == '.' || s[0] == '-' || s[len - 1] == '-') return 0;
  int prev_dot = 0;
  for (size_t i = 0; i < len; i++) {
    unsigned char c = (unsigned char)s[i];
    int ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-';
    if (!ok) return 0;
    if (c == '.' && prev_dot) return 0;
    prev_dot = (c == '.');
  }
  return 1;
}

static int NetIsBlockedIPv4(uint32_t ip_hbo) {
  uint8_t a = (uint8_t)(ip_hbo >> 24);
  uint8_t b = (uint8_t)(ip_hbo >> 16);
  if (a == 0 || a == 10 || a == 127) return 1;
  if (a == 100 && b >= 64 && b <= 127) return 1;
  if (a == 169 && b == 254) return 1;
  if (a == 172 && b >= 16 && b <= 31) return 1;
  if (a == 192 && b == 168) return 1;
  if (a == 198 && (b == 18 || b == 19)) return 1;
  if (a >= 224) return 1;
  return 0;
}

static int NetIsBlockedSockAddr(const struct sockaddr *sa) {
  if (!sa) return 1;
  if (sa->sa_family == AF_INET) {
    const struct sockaddr_in *in = (const struct sockaddr_in *)sa;
    return NetIsBlockedIPv4(ntohl(in->sin_addr.s_addr));
  }
  if (sa->sa_family == AF_INET6) {
    const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)sa;
    const uint8_t *b = in6->sin6_addr.s6_addr;
    int z12 = 1;
    for (int i = 0; i < 12; i++) if (b[i] != 0) z12 = 0;
    if (z12) return 1; /* ::, ::1, and deprecated IPv4-compatible ::a.b.c.d */
    if (b[0] == 0xfe && (b[1] & 0xc0) == 0x80) return 1;
    if ((b[0] & 0xfe) == 0xfc) return 1;
    if (b[0] == 0xff) return 1;
    if (b[0] == 0x20 && b[1] == 0x02) return 1; /* 6to4 */
    if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0x00 && b[3] == 0x00) return 1; /* Teredo */
    if (b[0] == 0x00 && b[1] == 0x64 && b[2] == 0xff && b[3] == 0x9b) return 1; /* NAT64 */
    int z10 = 1;
    for (int i = 0; i < 10; i++) if (b[i] != 0) z10 = 0;
    if (z10 && b[10] == 0xff && b[11] == 0xff) {
      uint32_t ip4 = ((uint32_t)b[12] << 24) | ((uint32_t)b[13] << 16) |
                     ((uint32_t)b[14] << 8) | (uint32_t)b[15];
      return NetIsBlockedIPv4(ip4);
    }
    int z8 = 1;
    for (int i = 0; i < 8; i++) if (b[i] != 0) z8 = 0;
    if (z8 && b[8] == 0xff && b[9] == 0xff && b[10] == 0 && b[11] == 0) return 1; /* ::ffff:0:0:0/96 */
    return 0;
  }
  return 1;
}

static int NetDecodeChunked(const char *src, size_t slen, char **out, size_t *out_len) {
  size_t cap = slen + 1, pos = 0, opos = 0;
  char *buf = (char *)malloc(cap);
  if (!buf) return 0;
  while (pos < slen) {
    const char *le = (const char *)memchr(src + pos, '\n', slen - pos);
    if (!le) { free(buf); return 0; }
    size_t lsz = (size_t)(le - (src + pos));
    const char *line = src + pos;
    pos = (size_t)(le - src) + 1;
    size_t chunk_sz = 0, digits = 0;
    for (size_t i = 0; i < lsz; i++) {
      char c = line[i];
      if (c == ';' || c == '\r' || c == ' ') break;
      unsigned v = (c >= '0' && c <= '9') ? (unsigned)(c - '0') :
                   (c >= 'a' && c <= 'f') ? (unsigned)(c - 'a' + 10) :
                   (c >= 'A' && c <= 'F') ? (unsigned)(c - 'A' + 10) : 99u;
      if (v > 15 || chunk_sz > (16u * 1024u * 1024u)) { free(buf); return 0; }
      chunk_sz = (chunk_sz << 4) | v;
      digits++;
    }
    if (digits == 0) { free(buf); return 0; }
    if (chunk_sz == 0) break;
    if (chunk_sz > slen - pos || opos + chunk_sz >= cap) { free(buf); return 0; }
    memcpy(buf + opos, src + pos, chunk_sz);
    opos += chunk_sz;
    pos += chunk_sz;
    if (pos < slen && src[pos] == '\r') pos++;
    if (pos < slen && src[pos] == '\n') pos++;
  }
  buf[opos] = '\0';
  *out = buf; *out_len = opos;
  return 1;
}

static const char *NetFindHeaderValueCI(const char *hdrs, size_t hlen, const char *key) {
  size_t klen = strlen(key);
  for (size_t i = 0; i + klen < hlen; i++) {
    if (i > 0 && hdrs[i - 1] != '\n') continue;
    int km = 1;
    for (size_t j = 0; j < klen; j++) {
      char a = hdrs[i + j], b = key[j];
      if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
      if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
      if (a != b) { km = 0; break; }
    }
    if (!km || hdrs[i + klen] != ':') continue;
    const char *vp = hdrs + i + klen + 1;
    while ((size_t)(vp - hdrs) < hlen && (*vp == ' ' || *vp == '\t')) vp++;
    return vp;
  }
  return NULL;
}

static int NetHeaderContainsCI(const char *hdrs, size_t hlen, const char *key, const char *val_sub) {
  const char *vp = NetFindHeaderValueCI(hdrs, hlen, key);
  if (!vp) return 0;
  if (!val_sub) return 1;
  size_t vlen = strlen(val_sub);
  const char *ve = (const char *)memchr(vp, '\n', hlen - (size_t)(vp - hdrs));
  if (!ve) ve = hdrs + hlen;
  for (const char *q = vp; (size_t)(ve - q) >= vlen; q++) {
    int vm = 1;
    for (size_t j = 0; j < vlen; j++) {
      char a = q[j], b = val_sub[j];
      if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
      if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
      if (a != b) { vm = 0; break; }
    }
    if (vm) return 1;
  }
  return 0;
}

int ExecuteStdlibNet(VM *vm, VMTask *task, const char *name, int argc,
                     AKSValue **stacktopptr) {
  AKSValue *stacktop = *stacktopptr;
  AKSValue *stacklimit = task->stack + (task->stackcap > 0 ? task->stackcap : MAXSTACK);
#define PUSH(val) AKS_STDLIB_PUSH(val)
#define POP() AKS_STDLIB_POP()

  if (strcmp(name, "SocketListenSync") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: SocketListenSync() expects 1 argument (port)\n");
      return -1;
    }
    AKSValue port_val = POP();
    int port = (int)ValToInt(port_val);
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s != INVALID_SOCKET) {
      int opt = 1;
      setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
      struct sockaddr_in sin;
      sin.sin_family = AF_INET;
      sin.sin_addr.s_addr = INADDR_ANY;
      sin.sin_port = htons((u_short)port);
      if (bind(s, (struct sockaddr *)&sin, sizeof(sin)) == 0) {
        listen(s, 16);
      } else {
#ifdef _WIN32
        closesocket(s);
#else
        close((int)s);
#endif
        s = INVALID_SOCKET;
      }
    }
    ValFree(&port_val);
    PUSH(ValInt((int64_t)s));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SocketAcceptSync") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: SocketAcceptSync() expects 1 argument "
                      "(server_sock)\n");
      return -1;
    }
    AKSValue s_val = POP();
    SOCKET s = (SOCKET)ValToInt(s_val);
    SOCKET client = accept(s, NULL, NULL);
    ValFree(&s_val);
    PUSH(ValInt((int64_t)client));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SocketConnectSync") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: SocketConnectSync() expects 2 arguments "
                      "(host, port)\n");
      return -1;
    }
    AKSValue port_val = POP();
    AKSValue host_val = POP();
    int port = (int)ValToInt(port_val);
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s != INVALID_SOCKET && ValKind(host_val) == VALSTR) {
      struct sockaddr_in sin;
      sin.sin_family = AF_INET;
      sin.sin_port = htons((u_short)port);
      sin.sin_addr.s_addr = inet_addr(ValToStrPtr(host_val)->data);
      if (connect(s, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
#ifdef _WIN32
        closesocket(s);
#else
        close((int)s);
#endif
        s = INVALID_SOCKET;
      }
    }
    ValFree(&host_val);
    ValFree(&port_val);
    PUSH(ValInt((int64_t)s));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SocketSendSync") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: SocketSendSync() expects 2 arguments (sock, data)\n");
      return -1;
    }
    AKSValue data_val = POP();
    AKSValue s_val = POP();
    SOCKET s = (SOCKET)ValToInt(s_val);
    int sent = 0;
    if (s != INVALID_SOCKET && ValKind(data_val) == VALSTR) {
      const char *data = ValToStrPtr(data_val)->data;
      int len = ValToStrPtr(data_val)->len;
      sent = send(s, data, len, 0);
    }
    ValFree(&data_val);
    ValFree(&s_val);
    PUSH(ValInt(sent));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SocketRecvSync") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: SocketRecvSync() expects 2 arguments "
                      "(sock, max_bytes)\n");
      return -1;
    }
    AKSValue max_val = POP();
    AKSValue s_val = POP();
    SOCKET s = (SOCKET)ValToInt(s_val);
    int max_bytes = (int)ValToInt(max_val);
    if (max_bytes <= 0)
      max_bytes = 4096;
    if (max_bytes > 1048576)
      max_bytes = 1048576;

    char *buf = malloc((size_t)max_bytes + 1);
    int recvd = 0;
    if (s != INVALID_SOCKET) {
      recvd = recv(s, buf, max_bytes, 0);
      if (recvd < 0)
        recvd = 0;
    }
    buf[recvd] = '\0';
    AKSValue str_res = ValStrLen(buf, recvd);
    free(buf);
    ValFree(&max_val);
    ValFree(&s_val);
    PUSH(str_res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SocketClose") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: SocketClose() expects 1 argument (sock)\n");
      return -1;
    }
    AKSValue s_val = POP();
    SOCKET s = (SOCKET)ValToInt(s_val);
    if (s != INVALID_SOCKET) {
#ifdef _WIN32
      closesocket(s);
#else
      close((int)s);
#endif
    }
    ValFree(&s_val);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "UdpSocketBind") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: UdpSocketBind() expects 1 argument (port)\n");
      return -1;
    }
    AKSValue port_val = POP();
    int port = (int)ValToInt(port_val);
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s != INVALID_SOCKET) {
      int opt = 1;
      setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
      struct sockaddr_in sin;
      memset(&sin, 0, sizeof(sin));
      sin.sin_family = AF_INET;
      sin.sin_addr.s_addr = INADDR_ANY;
      sin.sin_port = htons((u_short)port);
      if (bind(s, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
#ifdef _WIN32
        closesocket(s);
#else
        close((int)s);
#endif
        s = INVALID_SOCKET;
      }
    }
    ValFree(&port_val);
    PUSH(ValInt((int64_t)s));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "UdpSocketNew") == 0) {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    PUSH(ValInt((int64_t)s));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "UdpSocketSendTo") == 0) {
    if (argc != 4) {
      fprintf(stderr, "Runtime error: UdpSocketSendTo() expects 4 arguments "
                      "(sock, host, port, data)\n");
      return -1;
    }
    AKSValue data_val = POP();
    AKSValue port_val = POP();
    AKSValue host_val = POP();
    AKSValue s_val = POP();
    SOCKET s = (SOCKET)ValToInt(s_val);
    int sent = 0;
    if (s != INVALID_SOCKET && ValKind(host_val) == VALSTR &&
        ValKind(data_val) == VALSTR) {
      struct sockaddr_in dest;
      memset(&dest, 0, sizeof(dest));
      dest.sin_family = AF_INET;
      dest.sin_port = htons((u_short)ValToInt(port_val));
      dest.sin_addr.s_addr = inet_addr(ValToStrPtr(host_val)->data);
      sent = sendto(s, ValToStrPtr(data_val)->data, ValToStrPtr(data_val)->len,
                    0, (struct sockaddr *)&dest, sizeof(dest));
    }
    ValFree(&data_val);
    ValFree(&port_val);
    ValFree(&host_val);
    ValFree(&s_val);
    PUSH(ValInt(sent));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "UdpSocketRecvFrom") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: UdpSocketRecvFrom() expects 2 arguments "
                      "(sock, max_bytes)\n");
      return -1;
    }
    AKSValue max_val = POP();
    AKSValue s_val = POP();
    SOCKET s = (SOCKET)ValToInt(s_val);
    int max_bytes = (int)ValToInt(max_val);
    if (max_bytes <= 0)
      max_bytes = 4096;
    if (max_bytes > 65536)
      max_bytes = 65536;
    char *buf = (char *)malloc((size_t)max_bytes + 1);
    struct sockaddr_in from;
#ifdef _WIN32
    int fromlen = sizeof(from);
#else
    socklen_t fromlen = sizeof(from);
#endif
    int recvd = 0;
    if (s != INVALID_SOCKET) {
      recvd =
          recvfrom(s, buf, max_bytes, 0, (struct sockaddr *)&from, &fromlen);
      if (recvd < 0)
        recvd = 0;
    }
    buf[recvd] = '\0';
    AKSValue str_res = ValStrLen(buf, recvd);
    free(buf);
    ValFree(&max_val);
    ValFree(&s_val);
    PUSH(str_res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "UdpSocketClose") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: UdpSocketClose() expects 1 argument (sock)\n");
      return -1;
    }
    AKSValue s_val = POP();
    SOCKET s = (SOCKET)ValToInt(s_val);
    if (s != INVALID_SOCKET) {
#ifdef _WIN32
      closesocket(s);
#else
      close((int)s);
#endif
    }
    ValFree(&s_val);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "NamedPipeCreateServer") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: NamedPipeCreateServer() expects 1 argument (name)\n");
      return -1;
    }
    AKSValue name_val = POP();
    int64_t handleId = 0;
    if (ValKind(name_val) == VALSTR) {
#ifdef _WIN32
      const char *pName = ValToStrPtr(name_val)->data;
      HANDLE hPipe = CreateNamedPipeA(pName, PIPE_ACCESS_DUPLEX,
                                      PIPE_TYPE_MESSAGE |
                                          PIPE_READMODE_MESSAGE | PIPE_NOWAIT,
                                      1, 4096, 4096, 0, NULL);
      if (hPipe != INVALID_HANDLE_VALUE) {
        handleId = (int64_t)(uintptr_t)hPipe;
      }
#endif
    }
    ValFree(&name_val);
    PUSH(ValInt(handleId));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "NamedPipeCall") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: NamedPipeCall() expects 2 arguments (name, msg)\n");
      return -1;
    }
    AKSValue msg_val = POP();
    AKSValue name_val = POP();
    AKSValue res = ValNull();
    if (ValKind(name_val) == VALSTR && ValKind(msg_val) == VALSTR) {
#ifdef _WIN32
      const char *pName = ValToStrPtr(name_val)->data;
      AKSString *msgStr = ValToStrPtr(msg_val);
      char readBuf[4096];
      DWORD bytesRead = 0;
      BOOL ok = CallNamedPipeA(pName, (LPVOID)msgStr->data, (DWORD)msgStr->len,
                               readBuf, sizeof(readBuf) - 1, &bytesRead, 500);
      if (ok && bytesRead > 0) {
        readBuf[bytesRead] = '\0';
        res = ValStrLen(readBuf, (int)bytesRead);
      }
#endif
    }
    ValFree(&msg_val);
    ValFree(&name_val);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "NamedPipeClose") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: NamedPipeClose() expects 1 argument (handle)\n");
      return -1;
    }
    AKSValue h_val = POP();
    int ok = 0;
#ifdef _WIN32
    HANDLE hPipe = (HANDLE)(uintptr_t)ValToInt(h_val);
    if (hPipe != NULL && hPipe != INVALID_HANDLE_VALUE) {
      ok = CloseHandle(hPipe) ? 1 : 0;
    }
#endif
    ValFree(&h_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "RawDnsResolveC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: RawDnsResolveC() expects 2 arguments "
                      "(domain, type_str)\n");
      return -1;
    }
    AKSValue TypeVal = POP(), DomainVal = POP();
    AKSValue ResultArr = ValArr(0);
    AKSArray *Arr = ValToArr(ResultArr);

    if (ValKind(DomainVal) == VALSTR && ValKind(TypeVal) == VALSTR) {
      AKSString *Domain = ValToStrPtr(DomainVal);
      AKSString *TypeStr = ValToStrPtr(TypeVal);
#ifdef _WIN32
      WORD wType = DNS_TYPE_A;
      if (strcmp(TypeStr->data, "AAAA") == 0)
        wType = DNS_TYPE_AAAA;
      else if (strcmp(TypeStr->data, "MX") == 0)
        wType = DNS_TYPE_MX;
      else if (strcmp(TypeStr->data, "TXT") == 0)
        wType = DNS_TYPE_TEXT;

      PDNS_RECORD pDnsRecord = NULL;
      DNS_STATUS status = DnsQuery_A(Domain->data, wType, DNS_QUERY_STANDARD,
                                     NULL, &pDnsRecord, NULL);
      if (status == ERROR_SUCCESS && pDnsRecord != NULL) {
        PDNS_RECORD cur = pDnsRecord;
        while (cur != NULL) {
          if (cur->wType == wType) {
            char rec_buf[256] = {0};
            if (cur->wType == DNS_TYPE_A) {
              IN_ADDR ip;
              ip.S_un.S_addr = cur->Data.A.IpAddress;
              snprintf(rec_buf, sizeof(rec_buf), "%u.%u.%u.%u",
                       ip.S_un.S_un_b.s_b1, ip.S_un.S_un_b.s_b2,
                       ip.S_un.S_un_b.s_b3, ip.S_un.S_un_b.s_b4);
            } else if (cur->wType == DNS_TYPE_AAAA) {
              IP6_ADDRESS ip6 = cur->Data.AAAA.Ip6Address;
              snprintf(
                  rec_buf, sizeof(rec_buf), "%x:%x:%x:%x:%x:%x:%x:%x",
                  ntohs(((uint16_t *)&ip6)[0]), ntohs(((uint16_t *)&ip6)[1]),
                  ntohs(((uint16_t *)&ip6)[2]), ntohs(((uint16_t *)&ip6)[3]),
                  ntohs(((uint16_t *)&ip6)[4]), ntohs(((uint16_t *)&ip6)[5]),
                  ntohs(((uint16_t *)&ip6)[6]), ntohs(((uint16_t *)&ip6)[7]));
            } else if (cur->wType == DNS_TYPE_MX) {
              snprintf(rec_buf, sizeof(rec_buf), "%u %s",
                       cur->Data.MX.wPreference, cur->Data.MX.pNameExchange);
            } else if (cur->wType == DNS_TYPE_TEXT) {
              if (cur->Data.TXT.dwStringCount > 0 &&
                  cur->Data.TXT.pStringArray[0]) {
                snprintf(rec_buf, sizeof(rec_buf), "%s",
                         cur->Data.TXT.pStringArray[0]);
              }
            }
            if (rec_buf[0] != '\0') {
              AksArrPush(Arr, ValStr(rec_buf));
            }
          }
          cur = cur->pNext;
        }
        DnsRecordListFree(pDnsRecord, DnsFreeRecordList);
      }
#else
      if (strcmp(TypeStr->data, "A") == 0 || strcmp(TypeStr->data, "AAAA") == 0) {
        struct addrinfo hints, *res = NULL, *p = NULL;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = (strcmp(TypeStr->data, "AAAA") == 0) ? AF_INET6 : AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(Domain->data, NULL, &hints, &res) == 0 && res) {
          for (p = res; p != NULL; p = p->ai_next) {
            char ipstr[INET6_ADDRSTRLEN] = {0};
            const void *addr_ptr = NULL;
            if (p->ai_family == AF_INET)
              addr_ptr = &((struct sockaddr_in *)p->ai_addr)->sin_addr;
            else if (p->ai_family == AF_INET6)
              addr_ptr = &((struct sockaddr_in6 *)p->ai_addr)->sin6_addr;
            if (addr_ptr && inet_ntop(p->ai_family, addr_ptr, ipstr, sizeof(ipstr))) {
              int dup = 0;
              for (int k = 0; k < Arr->count; k++) {
                if (ValKind(Arr->items[k]) == VALSTR &&
                    strcmp(ValToStrPtr(Arr->items[k])->data, ipstr) == 0) {
                  dup = 1;
                  break;
                }
              }
              if (!dup)
                AksArrPush(Arr, ValStr(ipstr));
            }
          }
          freeaddrinfo(res);
        }
      }
#endif
    }
    ValFree(&DomainVal);
    ValFree(&TypeVal);
    PUSH(ResultArr);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "WebSocketFrameEncodeC") == 0) {
    if (argc != 4) {
      fprintf(stderr, "Runtime error: WebSocketFrameEncodeC() expects 4 "
                      "arguments (payload, opcode, is_masked, mask_key)\n");
      return -1;
    }
    AKSValue MaskKeyV = POP(), MaskedV = POP(), OpcodeV = POP(),
             PayloadV = POP();
    char *OutHex = NULL;
    static const char hexchars[] = "0123456789abcdef";

    if (ValKind(PayloadV) == VALSTR) {
      AKSString *Payload = ValToStrPtr(PayloadV);
      int opcode = (int)ValToInt(OpcodeV) & 0x0F;
      int is_masked = ValIsTruthy(MaskedV);
      uint32_t mask_key = (uint32_t)ValToInt(MaskKeyV);

      size_t payload_len = Payload->len;
      size_t header_len = 2;
      if (payload_len <= 125) {
        header_len = 2;
      } else if (payload_len <= 65535) {
        header_len = 4;
      } else {
        header_len = 10;
      }
      if (is_masked)
        header_len += 4;

      size_t total_frame_len = header_len + payload_len;
      uint8_t *frame = malloc(total_frame_len > 0 ? total_frame_len : 1);
      if (frame) {
        frame[0] = 0x80 | (uint8_t)opcode;
        size_t idx = 1;
        uint8_t mask_bit = is_masked ? 0x80 : 0x00;

        if (payload_len <= 125) {
          frame[idx++] = mask_bit | (uint8_t)payload_len;
        } else if (payload_len <= 65535) {
          frame[idx++] = mask_bit | 126;
          frame[idx++] = (uint8_t)(payload_len >> 8);
          frame[idx++] = (uint8_t)(payload_len & 0xFF);
        } else {
          frame[idx++] = mask_bit | 127;
          for (int i = 7; i >= 0; i--) {
            frame[idx++] = (uint8_t)((payload_len >> (i * 8)) & 0xFF);
          }
        }

        uint8_t mask_bytes[4];
        if (is_masked) {
          mask_bytes[0] = (uint8_t)(mask_key >> 24);
          mask_bytes[1] = (uint8_t)(mask_key >> 16);
          mask_bytes[2] = (uint8_t)(mask_key >> 8);
          mask_bytes[3] = (uint8_t)(mask_key & 0xFF);
          memcpy(frame + idx, mask_bytes, 4);
          idx += 4;
        }

        for (size_t i = 0; i < payload_len; i++) {
          uint8_t b = (uint8_t)Payload->data[i];
          if (is_masked) {
            b ^= mask_bytes[i % 4];
          }
          frame[idx + i] = b;
        }

        OutHex = malloc(total_frame_len * 2 + 1);
        for (size_t i = 0; i < total_frame_len; i++) {
          OutHex[i * 2] = hexchars[(frame[i] >> 4) & 0x0F];
          OutHex[i * 2 + 1] = hexchars[frame[i] & 0x0F];
        }
        OutHex[total_frame_len * 2] = '\0';
        free(frame);
      }
    }

    ValFree(&PayloadV);
    ValFree(&OpcodeV);
    ValFree(&MaskedV);
    ValFree(&MaskKeyV);

    PUSH(ValStr(OutHex ? OutHex : ""));
    if (OutHex)
      free(OutHex);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "WebSocketFrameDecodeC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: WebSocketFrameDecodeC() expects 1 "
                      "argument (frame_hex)\n");
      return -1;
    }
    AKSValue HexVal = POP();
    int fin = 0, opcode = 0, is_masked = 0;
    char *PayloadStr = NULL;
    int payload_len = 0;

    if (ValKind(HexVal) == VALSTR) {
      AKSString *H = ValToStrPtr(HexVal);
      size_t frame_len = H->len / 2;
      if (frame_len >= 2) {
        uint8_t *frame = malloc(frame_len);
        for (size_t i = 0; i < frame_len; i++) {
          char c1 = H->data[i * 2], c2 = H->data[i * 2 + 1];
          uint8_t b1 =
              (c1 >= '0' && c1 <= '9')
                  ? (c1 - '0')
                  : ((c1 >= 'a' && c1 <= 'f')
                         ? (c1 - 'a' + 10)
                         : ((c1 >= 'A' && c1 <= 'F') ? (c1 - 'A' + 10) : 0));
          uint8_t b2 =
              (c2 >= '0' && c2 <= '9')
                  ? (c2 - '0')
                  : ((c2 >= 'a' && c2 <= 'f')
                         ? (c2 - 'a' + 10)
                         : ((c2 >= 'A' && c2 <= 'F') ? (c2 - 'A' + 10) : 0));
          frame[i] = (b1 << 4) | b2;
        }

        fin = (frame[0] & 0x80) ? 1 : 0;
        opcode = frame[0] & 0x0F;
        is_masked = (frame[1] & 0x80) ? 1 : 0;
        uint64_t len_field = frame[1] & 0x7F;
        size_t idx = 2;

        if (len_field == 126 && frame_len >= idx + 2) {
          len_field = (((uint64_t)frame[idx]) << 8) | frame[idx + 1];
          idx += 2;
        } else if (len_field == 127 && frame_len >= idx + 8) {
          len_field = 0;
          for (int i = 0; i < 8; i++)
            len_field = (len_field << 8) | frame[idx + i];
          idx += 8;
        }

        uint8_t mask_bytes[4] = {0};
        if (is_masked && frame_len >= idx + 4) {
          memcpy(mask_bytes, frame + idx, 4);
          idx += 4;
        }

        payload_len = (int)len_field;
        if (frame_len >= idx + len_field) {
          PayloadStr = malloc((size_t)len_field + 1);
          for (size_t i = 0; i < len_field; i++) {
            uint8_t b = frame[idx + i];
            if (is_masked)
              b ^= mask_bytes[i % 4];
            PayloadStr[i] = (char)b;
          }
          PayloadStr[len_field] = '\0';
        }
        free(frame);
      }
    }
    ValFree(&HexVal);

    AKSValue Res = ValStruct("WebSocketFrame");
    AKSStruct *S = ValToObj(Res);
    S->fieldcount = 5;
    S->fieldnames = malloc(5 * sizeof(char *));
    S->fieldvals = malloc(5 * sizeof(AKSValue));
    S->fieldnames[0] = strdup("fin");
    S->fieldvals[0] = ValBool(fin);
    S->fieldnames[1] = strdup("opcode");
    S->fieldvals[1] = ValInt(opcode);
    S->fieldnames[2] = strdup("masked");
    S->fieldvals[2] = ValBool(is_masked);
    S->fieldnames[3] = strdup("payload");
    S->fieldvals[3] = ValStr(PayloadStr ? PayloadStr : "");
    S->fieldnames[4] = strdup("payload_len");
    S->fieldvals[4] = ValInt(payload_len);
    if (PayloadStr)
      free(PayloadStr);

    PUSH(Res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "IcmpPingEchoC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: IcmpPingEchoC() expects 2 arguments "
                      "(host, timeout_ms)\n");
      return -1;
    }
    AKSValue TimeoutV = POP(), HostV = POP();
    int success = 0, rtt_ms = 0, status_code = -1, bytes = 0, ttl = 0;

    if (ValKind(HostV) == VALSTR) {
#ifdef _WIN32
      AKSString *Host = ValToStrPtr(HostV);
      DWORD timeout = (DWORD)ValToInt(TimeoutV);
      if (timeout <= 0)
        timeout = 1000;
      HANDLE hIcmp = IcmpCreateFile();
      if (hIcmp != INVALID_HANDLE_VALUE) {
        unsigned long ipaddr = inet_addr(Host->data);
        if (ipaddr == INADDR_NONE) {
          struct hostent *he = gethostbyname(Host->data);
          if (he && he->h_addr_list && he->h_addr_list[0]) {
            ipaddr = *(unsigned long *)he->h_addr_list[0];
          }
        }

        if (ipaddr != INADDR_NONE) {
          char sendData[32] = "AKS Echo Ping Payload Test 1234";
          DWORD replySize = sizeof(ICMP_ECHO_REPLY) + sizeof(sendData) + 8;
          LPVOID replyBuffer = malloc(replySize);
          if (replyBuffer) {
            DWORD dwReplies =
                IcmpSendEcho(hIcmp, ipaddr, sendData, sizeof(sendData), NULL,
                             replyBuffer, replySize, timeout);
            if (dwReplies != 0) {
              PICMP_ECHO_REPLY pEchoReply = (PICMP_ECHO_REPLY)replyBuffer;
              success = (pEchoReply->Status == IP_SUCCESS);
              status_code = (int)pEchoReply->Status;
              rtt_ms = (int)pEchoReply->RoundTripTime;
              bytes = (int)pEchoReply->DataSize;
              ttl = (int)pEchoReply->Options.Ttl;
            }
            free(replyBuffer);
          }
        }
        IcmpCloseHandle(hIcmp);
      }
#endif
    }

    ValFree(&HostV);
    ValFree(&TimeoutV);

    AKSValue Res = ValStruct("IcmpPingResult");
    AKSStruct *S = ValToObj(Res);
    S->fieldcount = 5;
    S->fieldnames = malloc(5 * sizeof(char *));
    S->fieldvals = malloc(5 * sizeof(AKSValue));
    S->fieldnames[0] = strdup("success");
    S->fieldvals[0] = ValBool(success);
    S->fieldnames[1] = strdup("rtt_ms");
    S->fieldvals[1] = ValInt(rtt_ms);
    S->fieldnames[2] = strdup("status");
    S->fieldvals[2] = ValInt(status_code);
    S->fieldnames[3] = strdup("bytes");
    S->fieldvals[3] = ValInt(bytes);
    S->fieldnames[4] = strdup("ttl");
    S->fieldvals[4] = ValInt(ttl);

    PUSH(Res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Http11ParseRequestC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: Http11ParseRequestC() expects 1 argument "
                      "(raw_request)\n");
      return -1;
    }
    AKSValue ReqVal = POP();
    char method[32] = {0}, path[1024] = {0}, version[32] = {0};
    const char *body_start = "";

    AKSValue HeadersStruct = ValStruct("HttpHeaders");
    AKSStruct *Hdr = ValToObj(HeadersStruct);
    int hdr_cap = 16, hdr_count = 0;
    Hdr->fieldnames = malloc(hdr_cap * sizeof(char *));
    Hdr->fieldvals = malloc(hdr_cap * sizeof(AKSValue));
    Hdr->fieldcount = 0;

    if (ValKind(ReqVal) == VALSTR) {
      AKSString *R = ValToStrPtr(ReqVal);
      const char *p = R->data;
      const char *line_end = strstr(p, "\r\n");
      if (!line_end)
        line_end = strchr(p, '\n');
      if (line_end) {
        sscanf(p, "%31s %1023s %31s", method, path, version);
        p = (*line_end == '\r') ? line_end + 2 : line_end + 1;

        while (p && *p) {
          if (*p == '\r' && *(p + 1) == '\n') {
            body_start = p + 2;
            break;
          }
          if (*p == '\n') {
            body_start = p + 1;
            break;
          }
          const char *hdr_end = strstr(p, "\r\n");
          if (!hdr_end)
            hdr_end = strchr(p, '\n');
          if (!hdr_end)
            hdr_end = p + strlen(p);

          const char *colon = memchr(p, ':', hdr_end - p);
          if (colon) {
            size_t klen = colon - p;
            char *key = malloc(klen + 1);
            memcpy(key, p, klen);
            key[klen] = '\0';

            const char *vstart = colon + 1;
            while (vstart < hdr_end && (*vstart == ' ' || *vstart == '\t'))
              vstart++;
            size_t vlen = hdr_end - vstart;
            char *val = malloc(vlen + 1);
            memcpy(val, vstart, vlen);
            val[vlen] = '\0';

            if (hdr_count >= hdr_cap) {
              hdr_cap *= 2;
              Hdr->fieldnames =
                  realloc(Hdr->fieldnames, hdr_cap * sizeof(char *));
              Hdr->fieldvals =
                  realloc(Hdr->fieldvals, hdr_cap * sizeof(AKSValue));
            }
            Hdr->fieldnames[hdr_count] = key;
            Hdr->fieldvals[hdr_count] = ValStr(val);
            hdr_count++;
            Hdr->fieldcount = hdr_count;
            free(val);
          }
          p = (*hdr_end == '\r') ? hdr_end + 2 : hdr_end + 1;
        }
      }
    }
    ValFree(&ReqVal);

    AKSValue Res = ValStruct("Http11Request");
    AKSStruct *S = ValToObj(Res);
    S->fieldcount = 5;
    S->fieldnames = malloc(5 * sizeof(char *));
    S->fieldvals = malloc(5 * sizeof(AKSValue));
    S->fieldnames[0] = strdup("method");
    S->fieldvals[0] = ValStr(method);
    S->fieldnames[1] = strdup("path");
    S->fieldvals[1] = ValStr(path);
    S->fieldnames[2] = strdup("version");
    S->fieldvals[2] = ValStr(version);
    S->fieldnames[3] = strdup("headers");
    S->fieldvals[3] = HeadersStruct;
    S->fieldnames[4] = strdup("body");
    S->fieldvals[4] = ValStr(body_start ? body_start : "");

    PUSH(Res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Http11ParseResponseC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: Http11ParseResponseC() expects 1 "
                      "argument (raw_response)\n");
      return -1;
    }
    AKSValue RespVal = POP();
    char version[32] = {0}, status_text[128] = {0};
    int status_code = 0;
    const char *body_start = "";

    AKSValue HeadersStruct = ValStruct("HttpHeaders");
    AKSStruct *Hdr = ValToObj(HeadersStruct);
    int hdr_cap = 16, hdr_count = 0;
    Hdr->fieldnames = malloc(hdr_cap * sizeof(char *));
    Hdr->fieldvals = malloc(hdr_cap * sizeof(AKSValue));
    Hdr->fieldcount = 0;

    if (ValKind(RespVal) == VALSTR) {
      AKSString *R = ValToStrPtr(RespVal);
      const char *p = R->data;
      const char *line_end = strstr(p, "\r\n");
      if (!line_end)
        line_end = strchr(p, '\n');
      if (line_end) {
        sscanf(p, "%31s %d %127[^\r\n]", version, &status_code, status_text);
        p = (*line_end == '\r') ? line_end + 2 : line_end + 1;

        while (p && *p) {
          if (*p == '\r' && *(p + 1) == '\n') {
            body_start = p + 2;
            break;
          }
          if (*p == '\n') {
            body_start = p + 1;
            break;
          }
          const char *hdr_end = strstr(p, "\r\n");
          if (!hdr_end)
            hdr_end = strchr(p, '\n');
          if (!hdr_end)
            hdr_end = p + strlen(p);

          const char *colon = memchr(p, ':', hdr_end - p);
          if (colon) {
            size_t klen = colon - p;
            char *key = malloc(klen + 1);
            memcpy(key, p, klen);
            key[klen] = '\0';

            const char *vstart = colon + 1;
            while (vstart < hdr_end && (*vstart == ' ' || *vstart == '\t'))
              vstart++;
            size_t vlen = hdr_end - vstart;
            char *val = malloc(vlen + 1);
            memcpy(val, vstart, vlen);
            val[vlen] = '\0';

            if (hdr_count >= hdr_cap) {
              hdr_cap *= 2;
              Hdr->fieldnames =
                  realloc(Hdr->fieldnames, hdr_cap * sizeof(char *));
              Hdr->fieldvals =
                  realloc(Hdr->fieldvals, hdr_cap * sizeof(AKSValue));
            }
            Hdr->fieldnames[hdr_count] = key;
            Hdr->fieldvals[hdr_count] = ValStr(val);
            hdr_count++;
            Hdr->fieldcount = hdr_count;
            free(val);
          }
          p = (*hdr_end == '\r') ? hdr_end + 2 : hdr_end + 1;
        }
      }
    }
    ValFree(&RespVal);

    AKSValue Res = ValStruct("Http11Response");
    AKSStruct *S = ValToObj(Res);
    S->fieldcount = 5;
    S->fieldnames = malloc(5 * sizeof(char *));
    S->fieldvals = malloc(5 * sizeof(AKSValue));
    S->fieldnames[0] = strdup("status_code");
    S->fieldvals[0] = ValInt(status_code);
    S->fieldnames[1] = strdup("status_text");
    S->fieldvals[1] = ValStr(status_text);
    S->fieldnames[2] = strdup("version");
    S->fieldvals[2] = ValStr(version);
    S->fieldnames[3] = strdup("headers");
    S->fieldvals[3] = HeadersStruct;
    S->fieldnames[4] = strdup("body");
    S->fieldvals[4] = ValStr(body_start ? body_start : "");

    PUSH(Res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "UdpMulticastJoinC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: UdpMulticastJoinC() expects 2 args "
                      "(group_ip, port)\n");
      return -1;
    }
    AKSValue PrV = POP(), GV = POP();
    int mc_port = (int)ValToInt(PrV);
    const char *mc_grp =
        (ValKind(GV) == VALSTR) ? ValToStrPtr(GV)->data : "224.0.0.1";
    WSADATA mc_wsa;
    WSAStartup(MAKEWORD(2, 2), &mc_wsa);
    SOCKET mc_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    int mc_ok = 0;
    if (mc_sock != INVALID_SOCKET) {
      struct sockaddr_in mc_addr;
      memset(&mc_addr, 0, sizeof(mc_addr));
      mc_addr.sin_family = AF_INET;
      mc_addr.sin_port = htons((u_short)mc_port);
      mc_addr.sin_addr.s_addr = INADDR_ANY;
      int mc_reuse = 1;
      setsockopt(mc_sock, SOL_SOCKET, SO_REUSEADDR, (char *)&mc_reuse,
                 sizeof(mc_reuse));
      if (bind(mc_sock, (struct sockaddr *)&mc_addr, sizeof(mc_addr)) == 0) {
        struct ip_mreq mc_mreq;
        mc_mreq.imr_multiaddr.s_addr = inet_addr(mc_grp);
        mc_mreq.imr_interface.s_addr = INADDR_ANY;
        mc_ok = setsockopt(mc_sock, IPPROTO_IP, IP_ADD_MEMBERSHIP,
                           (char *)&mc_mreq, sizeof(mc_mreq)) == 0;
      }
      closesocket(mc_sock);
    }
    ValFree(&PrV);
    ValFree(&GV);
    PUSH(ValBool(mc_ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "WinHttpGetC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: WinHttpGetC() expects 1 arg (url)\n");
      return -1;
    }
    AKSValue UV = POP();
    AKSValue wh_res = ValNull();
    const char *rep_s = NULL;
    if (task && AksTaskReplayStr(task->active_capsule, task->capsule_mode, AKS_EVT_IO, &rep_s)) {
      if (rep_s) wh_res = ValStr(rep_s);
    } else {
#ifdef _WIN32
    const char *wh_url = (ValKind(UV) == VALSTR) ? ValToStrPtr(UV)->data : "";
    wchar_t wh_wurl[2048];
    MultiByteToWideChar(CP_UTF8, 0, wh_url, -1, wh_wurl, 2048);
    URL_COMPONENTSW wh_uc;
    memset(&wh_uc, 0, sizeof(wh_uc));
    wh_uc.dwStructSize = sizeof(wh_uc);
    wchar_t wh_host[512] = {0};
    wchar_t wh_path2[1024] = {0};
    wh_uc.lpszHostName = wh_host;
    wh_uc.dwHostNameLength = 511;
    wh_uc.lpszUrlPath = wh_path2;
    wh_uc.dwUrlPathLength = 1023;
    WinHttpCrackUrl(wh_wurl, 0, 0, &wh_uc);
    HINTERNET wh_sess =
        WinHttpOpen(L"AksVM/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (wh_sess) {
      BOOL wh_https = wh_uc.nScheme == INTERNET_SCHEME_HTTPS;
      HINTERNET wh_conn =
          WinHttpConnect(wh_sess, wh_host,
                         wh_uc.nPort ? wh_uc.nPort : (wh_https ? 443 : 80), 0);
      if (wh_conn) {
        HINTERNET wh_req = WinHttpOpenRequest(
            wh_conn, L"GET", wh_path2[0] ? wh_path2 : L"/", NULL,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
            wh_https ? WINHTTP_FLAG_SECURE : 0);
        if (wh_req) {
          if (WinHttpSendRequest(wh_req, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                 WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
            WinHttpReceiveResponse(wh_req, NULL);
            char *wh_body = NULL;
            size_t wh_blen = 0;
            DWORD wh_avail = 0, wh_rd = 0;
            while (WinHttpQueryDataAvailable(wh_req, &wh_avail) &&
                   wh_avail > 0) {
              wh_body = realloc(wh_body, wh_blen + wh_avail + 1);
              WinHttpReadData(wh_req, wh_body + wh_blen, wh_avail, &wh_rd);
              wh_blen += wh_rd;
            }
            if (wh_body) {
              wh_body[wh_blen] = 0;
              wh_res = ValStrLen(wh_body, (int)wh_blen);
              if (task) AksTaskRecordStr(task->active_capsule, task->capsule_mode, AKS_EVT_IO, "WinHttpGetC", wh_body);
              free(wh_body);
            }
          }
          WinHttpCloseHandle(wh_req);
        }
        WinHttpCloseHandle(wh_conn);
      }
      WinHttpCloseHandle(wh_sess);
    }
#endif
    if (task && ValKind(wh_res) == VALNULL) {
      AksTaskRecordStr(task->active_capsule, task->capsule_mode, AKS_EVT_IO, "WinHttpGetC", NULL);
    }
    }
    ValFree(&UV);
    PUSH(wh_res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "WinHttpPostC") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: WinHttpPostC() expects 3 args (url, "
                      "content_type, body)\n");
      return -1;
    }
    AKSValue bv2 = POP(), ctv = POP(), uv2 = POP();
    AKSValue wp_res = ValNull();
#ifdef _WIN32
    const char *wp_url = (ValKind(uv2) == VALSTR) ? ValToStrPtr(uv2)->data : "";
    const char *wp_ct =
        (ValKind(ctv) == VALSTR) ? ValToStrPtr(ctv)->data : "application/json";
    const char *wp_body2 =
        (ValKind(bv2) == VALSTR) ? ValToStrPtr(bv2)->data : "";
    int wp_blen = (ValKind(bv2) == VALSTR) ? ValToStrPtr(bv2)->len : 0;
    wchar_t wp_wurl[2048];
    MultiByteToWideChar(CP_UTF8, 0, wp_url, -1, wp_wurl, 2048);
    wchar_t wp_wct[256];
    MultiByteToWideChar(CP_UTF8, 0, wp_ct, -1, wp_wct, 256);
    URL_COMPONENTSW wp_uc;
    memset(&wp_uc, 0, sizeof(wp_uc));
    wp_uc.dwStructSize = sizeof(wp_uc);
    wchar_t wp_host[512] = {0};
    wchar_t wp_path3[1024] = {0};
    wp_uc.lpszHostName = wp_host;
    wp_uc.dwHostNameLength = 511;
    wp_uc.lpszUrlPath = wp_path3;
    wp_uc.dwUrlPathLength = 1023;
    WinHttpCrackUrl(wp_wurl, 0, 0, &wp_uc);
    HINTERNET wp_sess =
        WinHttpOpen(L"AksVM/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (wp_sess) {
      BOOL wp_https = wp_uc.nScheme == INTERNET_SCHEME_HTTPS;
      HINTERNET wp_conn =
          WinHttpConnect(wp_sess, wp_host,
                         wp_uc.nPort ? wp_uc.nPort : (wp_https ? 443 : 80), 0);
      if (wp_conn) {
        HINTERNET wp_req = WinHttpOpenRequest(
            wp_conn, L"POST", wp_path3[0] ? wp_path3 : L"/", NULL,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
            wp_https ? WINHTTP_FLAG_SECURE : 0);
        if (wp_req) {
          wchar_t wp_hdrs[512];
          swprintf(wp_hdrs, 512, L"Content-Type: %s\r\n", wp_wct);
          if (WinHttpSendRequest(wp_req, wp_hdrs, (DWORD)-1L, (LPVOID)wp_body2,
                                 (DWORD)wp_blen, (DWORD)wp_blen, 0)) {
            WinHttpReceiveResponse(wp_req, NULL);
            char *wp_rbody = NULL;
            size_t wp_rblen = 0;
            DWORD wp_avail2 = 0, wp_rd2 = 0;
            while (WinHttpQueryDataAvailable(wp_req, &wp_avail2) &&
                   wp_avail2 > 0) {
              wp_rbody = realloc(wp_rbody, wp_rblen + wp_avail2 + 1);
              WinHttpReadData(wp_req, wp_rbody + wp_rblen, wp_avail2, &wp_rd2);
              wp_rblen += wp_rd2;
            }
            if (wp_rbody) {
              wp_rbody[wp_rblen] = 0;
              wp_res = ValStrLen(wp_rbody, (int)wp_rblen);
              free(wp_rbody);
            }
          }
          WinHttpCloseHandle(wp_req);
        }
        WinHttpCloseHandle(wp_conn);
      }
      WinHttpCloseHandle(wp_sess);
    }
#endif
    ValFree(&bv2);
    ValFree(&ctv);
    ValFree(&uv2);
    PUSH(wp_res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "DnsResolve") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: DnsResolve() expects 1 argument, got %d\n", argc);
      return -1;
    }
    AKSValue hostnameval = POP();
    if (ValKind(hostnameval) != VALSTR) {
      fprintf(stderr,
              "Runtime error: DnsResolve() argument must be a string\n");
      ValFree(&hostnameval);
      return -1;
    }
    const char *hostname = ValToStrPtr(hostnameval)->data;
    struct addrinfo hints, *res;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    int err = getaddrinfo(hostname, NULL, &hints, &res);
    if (err != 0 || res == NULL) {
      PUSH(ValNull());
    } else {
      struct sockaddr_in *ipv4 = (struct sockaddr_in *)res->ai_addr;
      char ipstr[INET_ADDRSTRLEN];
      inet_ntop(AF_INET, &(ipv4->sin_addr), ipstr, sizeof(ipstr));
      PUSH(ValStr(ipstr));
      freeaddrinfo(res);
    }
    ValFree(&hostnameval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "TlsHandshake") == 0) {
    if (argc != 3) {
      fprintf(stderr,
              "Runtime error: TlsHandshake() expects 3 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue is_server_val = POP();
    AKSValue hostname_val = POP();
    AKSValue sock_val = POP();

    int sock = (int)ValToInt(sock_val);
    const char *hostname =
        (ValKind(hostname_val) == VALSTR && ValToStrPtr(hostname_val))
            ? ValToStrPtr(hostname_val)->data
            : "";
    int is_server = ValToBool(is_server_val);

    int tls_id = CreateTLSContext((SOCKET)sock, is_server);
    if (tls_id < 0) {
      PUSH(ValInt(-1));
    } else {
      int hs_res = PerformTLSHandshake(tls_id, hostname);
      if (hs_res < 0) {
        TLSCloseContext(tls_id);
        PUSH(ValInt(-1));
      } else {
        PUSH(ValInt(tls_id));
      }
    }
    ValFree(&is_server_val);
    ValFree(&hostname_val);
    ValFree(&sock_val);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "TlsSend") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: TlsSend() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue dataval = POP();
    AKSValue tls_id_val = POP();
    int tls_id = (int)ValToInt(tls_id_val);
    const char *data =
        (ValKind(dataval) == VALSTR && ValToStrPtr(dataval))
            ? ValToStrPtr(dataval)->data
            : "";
    int len =
        (ValKind(dataval) == VALSTR && ValToStrPtr(dataval))
            ? ValToStrPtr(dataval)->len
            : 0;

    int sent = TLSSendData(tls_id, data, len);
    PUSH(ValInt(sent));
    ValFree(&dataval);
    ValFree(&tls_id_val);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "TlsReceive") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: TlsReceive() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue maxval = POP();
    AKSValue tls_id_val = POP();
    int tls_id = (int)ValToInt(tls_id_val);
    int max_len = (int)ValToInt(maxval);
    if (max_len <= 0 || max_len > (16 << 20)) {
      ValFree(&maxval);
      ValFree(&tls_id_val);
      PUSH(ValStr(""));
      *stacktopptr = stacktop;
      return 1;
    }

    char *buf = malloc((size_t)max_len + 1);
    int recvd = buf ? TLSRecvData(tls_id, buf, max_len) : -1;
    if (recvd <= 0) {
      PUSH(ValStr(""));
    } else {
      if (recvd > max_len)
        recvd = max_len;
      buf[recvd] = '\0';
      AKSValue strval = ValStr(buf);
      ValToStrPtr(strval)->len = recvd;
      PUSH(strval);
    }
    free(buf);
    ValFree(&maxval);
    ValFree(&tls_id_val);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "TlsClose") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: TlsClose() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue tls_id_val = POP();
    int tls_id = (int)ValToInt(tls_id_val);
    TLSCloseContext(tls_id);
    ValFree(&tls_id_val);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SocketListen") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: SocketListen() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue portval = POP();
    int port = (int)ValToInt(portval);
    ValFree(&portval);

#ifdef _WIN32
    SOCKET s = WSASocket(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0,
                         WSA_FLAG_OVERLAPPED);
    if (s == INVALID_SOCKET) {
      PUSH(ValInt(-1));
      *stacktopptr = stacktop;
      return 1;
    }
    int opt = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));

    struct sockaddr_in addr;
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);
    if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) == SOCKET_ERROR) {
      closesocket(s);
      PUSH(ValInt(-1));
      *stacktopptr = stacktop;
      return 1;
    }
    if (listen(s, SOMAXCONN) == SOCKET_ERROR) {
      closesocket(s);
      PUSH(ValInt(-1));
      *stacktopptr = stacktop;
      return 1;
    }
    CreateIoCompletionPort((HANDLE)s, vm->iocp, (ULONG_PTR)s, 0);
    PUSH(ValInt((int64_t)s));
#else
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) {
      PUSH(ValInt(-1));
      *stacktopptr = stacktop;
      return 1;
    }
    int opt = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in addr;
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);
    if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) < 0 ||
        listen(s, 128) < 0) {
      close(s);
      PUSH(ValInt(-1));
      *stacktopptr = stacktop;
      return 1;
    }
    PUSH(ValInt(s));
#endif
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SocketAccept") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: SocketAccept() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue sockval = POP();
    int64_t listen_s = ValToInt(sockval);
    ValFree(&sockval);

    VMTask *t = CreateAsyncPendingTask(vm);

    if (listen_s < 0) {
      t->result = ValInt(-1);
      t->state = 3; // completed
      PUSH(ValTask(t));
      *stacktopptr = stacktop;
      return 1;
    }

#ifdef _WIN32
    SOCKET client_s = WSASocket(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0,
                                WSA_FLAG_OVERLAPPED);

    GUID GuidAcceptEx = WSAID_ACCEPTEX;
    LPFN_ACCEPTEX lpfnAcceptEx = NULL;
    DWORD dwBytes = 0;
    int ioctl_res =
        WSAIoctl((SOCKET)listen_s, SIO_GET_EXTENSION_FUNCTION_POINTER,
                 &GuidAcceptEx, sizeof(GuidAcceptEx), &lpfnAcceptEx,
                 sizeof(lpfnAcceptEx), &dwBytes, NULL, NULL);

    if (ioctl_res != 0 || !lpfnAcceptEx) {
      if (client_s != INVALID_SOCKET)
        closesocket(client_s);
      t->result = ValInt(-1);
      t->state = 3;
      PUSH(ValTask(t));
      *stacktopptr = stacktop;
      return 1;
    }

    AsyncIOContext *ctx = calloc(1, sizeof(AsyncIOContext));
    ctx->task = t;
    ctx->handle = (HANDLE)listen_s;
    ctx->buffer = malloc(1024); // buffer for addresses
    ctx->op_type = 4;           // accept
    ctx->extra = (void *)(uintptr_t)client_s;

    BOOL res = lpfnAcceptEx((SOCKET)listen_s, client_s, ctx->buffer, 0,
                            sizeof(struct sockaddr_in) + 16,
                            sizeof(struct sockaddr_in) + 16, &dwBytes,
                            &ctx->overlapped);
    if (!res && GetLastError() != ERROR_IO_PENDING) {
      closesocket(client_s);
      free(ctx->buffer);
      free(ctx);
      t->result = ValInt(-1);
      t->state = 3;
    }
#else
#ifdef AKS_USE_IO_URING
    AsyncIOContext *ctx = calloc(1, sizeof(AsyncIOContext));
    ctx->task = t;
    ctx->handle = (HANDLE)(uintptr_t)listen_s;
    ctx->op_type = 4;

    struct io_uring_sqe *sqe = io_uring_get_sqe(&vm->ring);
    io_uring_prep_accept(sqe, (int)listen_s, NULL, NULL, 0);
    io_uring_sqe_set_data(sqe, ctx);
    io_uring_submit(&vm->ring);
#else
    int client_fd = accept((int)listen_s, NULL, NULL);
    if (client_fd >= 0) {
      t->result = ValInt(client_fd);
    } else {
      t->result = ValInt(-1);
    }
    t->state = 3;
#endif
#endif

    PUSH(ValTask(t));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SocketConnect") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: SocketConnect() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue portval = POP();
    AKSValue hostval = POP();
    int port = (int)ValToInt(portval);
    const char *host =
        (ValKind(hostval) == VALSTR) ? ValToStrPtr(hostval)->data : "127.0.0.1";
    VMTask *t = CreateAsyncPendingTask(vm);

#ifdef _WIN32
    SOCKET s = WSASocket(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0,
                         WSA_FLAG_OVERLAPPED);
    if (s != INVALID_SOCKET) {
      struct sockaddr_in sin;
      sin.sin_family = AF_INET;
      sin.sin_port = htons((u_short)port);
      sin.sin_addr.s_addr = inet_addr(host);
      if (connect(s, (struct sockaddr *)&sin, sizeof(sin)) == 0) {
        CreateIoCompletionPort((HANDLE)s, vm->iocp, (ULONG_PTR)s, 0);
        t->result = ValInt((int64_t)s);
      } else {
        closesocket(s);
        t->result = ValInt(-1);
      }
    } else {
      t->result = ValInt(-1);
    }
    t->state = 3;
#else
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s != INVALID_SOCKET) {
      struct sockaddr_in sin;
      sin.sin_family = AF_INET;
      sin.sin_port = htons((u_short)port);
      sin.sin_addr.s_addr = inet_addr(host);
      if (connect(s, (struct sockaddr *)&sin, sizeof(sin)) == 0) {
        t->result = ValInt((int64_t)s);
      } else {
        close((int)s);
        t->result = ValInt(-1);
      }
    } else {
      t->result = ValInt(-1);
    }
    t->state = 3;
#endif

    ValFree(&hostval);
    ValFree(&portval);
    PUSH(ValTask(t));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SocketReceive") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: SocketReceive() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue maxval = POP();
    AKSValue sockval = POP();
    int64_t sock = ValToInt(sockval);
    int max_bytes = (int)ValToInt(maxval);
    ValFree(&maxval);
    ValFree(&sockval);

    VMTask *t = CreateAsyncPendingTask(vm);
    char *buf = malloc(max_bytes + 1);

#ifdef _WIN32
    AsyncIOContext *ctx = calloc(1, sizeof(AsyncIOContext));
    ctx->task = t;
    ctx->handle = (HANDLE)sock;
    ctx->buffer = buf;
    ctx->op_type = 2; // recv

    WSABUF wsabuf;
    wsabuf.buf = buf;
    wsabuf.len = max_bytes;
    DWORD flags = 0;
    int res =
        WSARecv((SOCKET)sock, &wsabuf, 1, NULL, &flags, &ctx->overlapped, NULL);
    if (res == SOCKET_ERROR && WSAGetLastError() != WSA_IO_PENDING) {
      free(buf);
      free(ctx);
      t->result = ValStr("");
      t->state = 3;
    }
#else
#ifdef AKS_USE_IO_URING
    AsyncIOContext *ctx = calloc(1, sizeof(AsyncIOContext));
    ctx->task = t;
    ctx->handle = (HANDLE)(uintptr_t)sock;
    ctx->buffer = buf;
    ctx->op_type = 2;

    struct io_uring_sqe *sqe = io_uring_get_sqe(&vm->ring);
    io_uring_prep_recv(sqe, (int)sock, buf, max_bytes, 0);
    io_uring_sqe_set_data(sqe, ctx);
    io_uring_submit(&vm->ring);
#else
    int bytes_recv = recv((int)sock, buf, max_bytes, 0);
    if (bytes_recv >= 0) {
      buf[bytes_recv] = '\0';
      t->result = ValStrLen(buf, bytes_recv);
    } else {
      t->result = ValStr("");
    }
    t->state = 3;
    free(buf);
#endif
#endif

    PUSH(ValTask(t));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SocketSend") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: SocketSend() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue strval = POP();
    AKSValue sockval = POP();
    int64_t sock = ValToInt(sockval);
    const char *str = ValToStrPtr(strval)->data;
    int len = ValToStrPtr(strval)->len;

    VMTask *t = CreateAsyncPendingTask(vm);
    char *buf = malloc(len + 1);
    memcpy(buf, str, len);
    buf[len] = '\0';

#ifdef _WIN32
    AsyncIOContext *ctx = calloc(1, sizeof(AsyncIOContext));
    ctx->task = t;
    ctx->handle = (HANDLE)sock;
    ctx->buffer = buf;
    ctx->op_type = 3; // send

    WSABUF wsabuf;
    wsabuf.buf = buf;
    wsabuf.len = len;
    int res =
        WSASend((SOCKET)sock, &wsabuf, 1, NULL, 0, &ctx->overlapped, NULL);
    if (res == SOCKET_ERROR && WSAGetLastError() != WSA_IO_PENDING) {
      free(buf);
      free(ctx);
      t->result = ValInt(0);
      t->state = 3;
    }
#else
#ifdef AKS_USE_IO_URING
    AsyncIOContext *ctx = calloc(1, sizeof(AsyncIOContext));
    ctx->task = t;
    ctx->handle = (HANDLE)(uintptr_t)sock;
    ctx->buffer = buf;
    ctx->op_type = 3;

    struct io_uring_sqe *sqe = io_uring_get_sqe(&vm->ring);
    io_uring_prep_send(sqe, (int)sock, buf, len, 0);
    io_uring_sqe_set_data(sqe, ctx);
    io_uring_submit(&vm->ring);
#else
    int bytes_sent = send((int)sock, buf, len, 0);
    if (bytes_sent >= 0) {
      t->result = ValInt(bytes_sent);
    } else {
      t->result = ValInt(0);
    }
    t->state = 3;
    free(buf);
#endif
#endif

    ValFree(&strval);
    ValFree(&sockval);
    PUSH(ValTask(t));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SocketAcceptSync") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: SocketAcceptSync() expects 1 argument\n");
      return -1;
    }
    AKSValue sockval = POP();
    int64_t listen_s = ValToInt(sockval);
    ValFree(&sockval);
    if (listen_s < 0) {
      PUSH(ValInt(-1));
      *stacktopptr = stacktop;
      return 1;
    }
#ifdef _WIN32
    SOCKET client_s = accept((SOCKET)listen_s, NULL, NULL);
    PUSH(ValInt((client_s != INVALID_SOCKET) ? (int64_t)client_s : -1));
#else
    int client_s = accept((int)listen_s, NULL, NULL);
    PUSH(ValInt(client_s));
#endif
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SocketConnectSync") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: SocketConnectSync() expects 2 arguments\n");
      return -1;
    }
    AKSValue portval = POP();
    AKSValue hostval = POP();
    const char *host =
        (ValKind(hostval) == VALSTR) ? ValToStrPtr(hostval)->data : "127.0.0.1";
    int port = (int)ValToInt(portval);
#ifdef _WIN32
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s != INVALID_SOCKET) {
      struct sockaddr_in sin;
      sin.sin_family = AF_INET;
      sin.sin_port = htons((u_short)port);
      sin.sin_addr.s_addr = inet_addr(host);
      if (connect(s, (struct sockaddr *)&sin, sizeof(sin)) == 0) {
        PUSH(ValInt((int64_t)s));
      } else {
        closesocket(s);
        PUSH(ValInt(-1));
      }
    } else {
      PUSH(ValInt(-1));
    }
#else
    int s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s >= 0) {
      struct sockaddr_in sin;
      sin.sin_family = AF_INET;
      sin.sin_port = htons((u_short)port);
      sin.sin_addr.s_addr = inet_addr(host);
      if (connect(s, (struct sockaddr *)&sin, sizeof(sin)) == 0) {
        PUSH(ValInt(s));
      } else {
        close(s);
        PUSH(ValInt(-1));
      }
    } else {
      PUSH(ValInt(-1));
    }
#endif
    ValFree(&hostval);
    ValFree(&portval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SocketSendSync") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: SocketSendSync() expects 2 arguments\n");
      return -1;
    }
    AKSValue strval = POP();
    AKSValue sockval = POP();
    int64_t sock = ValToInt(sockval);
    const char *str =
        (ValKind(strval) == VALSTR) ? ValToStrPtr(strval)->data : "";
    int len = (ValKind(strval) == VALSTR) ? ValToStrPtr(strval)->len : 0;
#ifdef _WIN32
    int res = send((SOCKET)sock, str, len, 0);
    PUSH(ValInt(res >= 0 ? res : 0));
#else
    int res = send((int)sock, str, len, 0);
    PUSH(ValInt(res >= 0 ? res : 0));
#endif
    ValFree(&strval);
    ValFree(&sockval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SocketReceiveSync") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: SocketReceiveSync() expects 2 arguments\n");
      return -1;
    }
    AKSValue maxval = POP();
    AKSValue sockval = POP();
    int64_t sock = ValToInt(sockval);
    int max_bytes = (int)ValToInt(maxval);
    ValFree(&maxval);
    ValFree(&sockval);
    if (max_bytes <= 0)
      max_bytes = 4096;
    char *buf = malloc(max_bytes + 1);
#ifdef _WIN32
    int res = recv((SOCKET)sock, buf, max_bytes, 0);
#else
    int res = recv((int)sock, buf, max_bytes, 0);
#endif
    if (res > 0) {
      buf[res] = '\0';
      PUSH(ValStrLen(buf, res));
    } else {
      PUSH(ValStr(""));
    }
    free(buf);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SocketClose") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: SocketClose() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue sockval = POP();
    int64_t sock = ValToInt(sockval);
    ValFree(&sockval);

#ifdef _WIN32
    closesocket((SOCKET)sock);
#else
    close((int)sock);
#endif
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "UdpSocket") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: UdpSocket() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue portval = POP();
    int port = (int)ValToInt(portval);
    ValFree(&portval);

#ifdef _WIN32
    SOCKET s = WSASocket(AF_INET, SOCK_DGRAM, IPPROTO_UDP, NULL, 0,
                         WSA_FLAG_OVERLAPPED);
    if (s == INVALID_SOCKET) {
      PUSH(ValInt(-1));
      *stacktopptr = stacktop;
      return 1;
    }
    struct sockaddr_in addr;
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);
    if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) == SOCKET_ERROR) {
      closesocket(s);
      PUSH(ValInt(-1));
      *stacktopptr = stacktop;
      return 1;
    }
    CreateIoCompletionPort((HANDLE)s, vm->iocp, (ULONG_PTR)s, 0);
    PUSH(ValInt((int64_t)s));
#else
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) {
      PUSH(ValInt(-1));
      *stacktopptr = stacktop;
      return 1;
    }
    struct sockaddr_in addr;
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);
    if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
      close(s);
      PUSH(ValInt(-1));
      *stacktopptr = stacktop;
      return 1;
    }
    PUSH(ValInt(s));
#endif
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "UdpSendTo") == 0) {
    if (argc != 4) {
      fprintf(stderr,
              "Runtime error: UdpSendTo() expects 4 arguments, got %d\n", argc);
      return -1;
    }
    AKSValue strval = POP();
    AKSValue portval = POP();
    AKSValue hostval = POP();
    AKSValue sockval = POP();
    int64_t sock = ValToInt(sockval);
    const char *host = ValToStrPtr(hostval)->data;
    int port = (int)ValToInt(portval);
    const char *str = ValToStrPtr(strval)->data;
    int len = ValToStrPtr(strval)->len;

    VMTask *t = CreateAsyncPendingTask(vm);
    char *buf = malloc(len + 1);
    memcpy(buf, str, len);
    buf[len] = '\0';

    struct sockaddr_in *target_addr = malloc(sizeof(struct sockaddr_in));
    memset(target_addr, 0, sizeof(struct sockaddr_in));
    target_addr->sin_family = AF_INET;
    target_addr->sin_port = htons(port);
    inet_pton(AF_INET, host, &target_addr->sin_addr);

#ifdef _WIN32
    AsyncIOContext *ctx = calloc(1, sizeof(AsyncIOContext));
    ctx->task = t;
    ctx->handle = (HANDLE)sock;
    ctx->buffer = buf;
    ctx->op_type = 3; // send
    ctx->extra = target_addr;

    WSABUF wsabuf;
    wsabuf.buf = buf;
    wsabuf.len = len;
    int res = WSASendTo((SOCKET)sock, &wsabuf, 1, NULL, 0,
                        (struct sockaddr *)target_addr,
                        sizeof(struct sockaddr_in), &ctx->overlapped, NULL);
    if (res == SOCKET_ERROR && WSAGetLastError() != WSA_IO_PENDING) {
      free(buf);
      free(target_addr);
      free(ctx);
      t->result = ValInt(0);
      t->state = 3;
    }
#else
#ifdef AKS_USE_IO_URING
    AsyncIOContext *ctx = calloc(1, sizeof(AsyncIOContext));
    ctx->task = t;
    ctx->handle = (HANDLE)(uintptr_t)sock;
    ctx->buffer = buf;
    ctx->op_type = 3;
    ctx->extra = target_addr;

    struct io_uring_sqe *sqe = io_uring_get_sqe(&vm->ring);
    io_uring_prep_sendto(sqe, (int)sock, buf, len, 0,
                         (struct sockaddr *)target_addr,
                         sizeof(struct sockaddr_in));
    io_uring_sqe_set_data(sqe, ctx);
    io_uring_submit(&vm->ring);
#else
    AsyncIOContext *ctx = calloc(1, sizeof(AsyncIOContext));
    ctx->task = t;
    ctx->handle = (HANDLE)(uintptr_t)sock;
    ctx->buffer = buf;
    ctx->op_type = 3;
    ctx->extra = target_addr;
    ctx->io_len = len;
    ctx->is_udp = 1;
    if (!PosixRegisterAsyncIo(vm, (int)sock, ctx, 1)) {
      int sent = (int)sendto((int)sock, buf, len, 0,
                             (struct sockaddr *)target_addr,
                             sizeof(struct sockaddr_in));
      t->result = ValInt(sent >= 0 ? sent : 0);
      t->state = 3;
      free(buf);
      free(target_addr);
      free(ctx);
    }
#endif
#endif

    ValFree(&strval);
    ValFree(&portval);
    ValFree(&hostval);
    ValFree(&sockval);
    PUSH(ValTask(t));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "UdpReceiveFrom") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: UdpReceiveFrom() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue maxval = POP();
    AKSValue sockval = POP();
    int64_t sock = ValToInt(sockval);
    int max_bytes = (int)ValToInt(maxval);
    ValFree(&maxval);
    ValFree(&sockval);

    VMTask *t = CreateAsyncPendingTask(vm);
    char *buf = malloc(max_bytes + 1);

    struct sockaddr_in *src_addr = malloc(sizeof(struct sockaddr_in));
    memset(src_addr, 0, sizeof(struct sockaddr_in));
    int *addr_len = malloc(sizeof(int));
    *addr_len = sizeof(struct sockaddr_in);

#ifdef _WIN32
    AsyncIOContext *ctx = calloc(1, sizeof(AsyncIOContext));
    ctx->task = t;
    ctx->handle = (HANDLE)sock;
    ctx->buffer = buf;
    ctx->op_type = 2; // recv
    ctx->extra = src_addr;

    WSABUF wsabuf;
    wsabuf.buf = buf;
    wsabuf.len = max_bytes;
    DWORD flags = 0;
    int res = WSARecvFrom((SOCKET)sock, &wsabuf, 1, NULL, &flags,
                          (struct sockaddr *)src_addr, addr_len,
                          &ctx->overlapped, NULL);
    if (res == SOCKET_ERROR && WSAGetLastError() != WSA_IO_PENDING) {
      free(buf);
      free(src_addr);
      free(addr_len);
      free(ctx);
      t->result = ValStr("");
      t->state = 3;
    }
#else
#ifdef AKS_USE_IO_URING
    AsyncIOContext *ctx = calloc(1, sizeof(AsyncIOContext));
    ctx->task = t;
    ctx->handle = (HANDLE)(uintptr_t)sock;
    ctx->buffer = buf;
    ctx->op_type = 2;
    ctx->extra = src_addr;
    ctx->io_len = max_bytes;
    ctx->is_udp = 1;
    free(addr_len);

    struct io_uring_sqe *sqe = io_uring_get_sqe(&vm->ring);
    io_uring_prep_recv(sqe, (int)sock, buf, max_bytes, 0);
    io_uring_sqe_set_data(sqe, ctx);
    io_uring_submit(&vm->ring);
#else
    AsyncIOContext *ctx = calloc(1, sizeof(AsyncIOContext));
    ctx->task = t;
    ctx->handle = (HANDLE)(uintptr_t)sock;
    ctx->buffer = buf;
    ctx->op_type = 2;
    ctx->extra = src_addr;
    ctx->io_len = max_bytes;
    ctx->is_udp = 1;
    free(addr_len);
    if (!PosixRegisterAsyncIo(vm, (int)sock, ctx, 0)) {
      socklen_t sl = sizeof(struct sockaddr_in);
      int recvd = (int)recvfrom((int)sock, buf, max_bytes, 0,
                                (struct sockaddr *)src_addr, &sl);
      if (recvd >= 0) {
        buf[recvd] = '\0';
        t->result = ValStrLen(buf, recvd);
      } else {
        t->result = ValStr("");
      }
      t->state = 3;
      free(buf);
      free(src_addr);
      free(ctx);
    }
#endif
#endif

    PUSH(ValTask(t));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HttpFetch") == 0) {
    if (argc < 2) {
      fprintf(stderr, "Runtime error: HttpFetch() expects at least 2 arguments "
                      "(method, url)\n");
      return -1;
    }
    AKSValue bodyval = (argc >= 4) ? POP() : ValStr("");
    AKSValue hdrval = (argc >= 3) ? POP() : ValStr("");
    AKSValue urlval = POP();
    AKSValue methodval = POP();
    int status_code = 0;
    char *resp_body = NULL;
    int resp_len = 0;
    if (ValKind(urlval) == VALSTR && ValToStrPtr(urlval) &&
        ValKind(methodval) == VALSTR && ValToStrPtr(methodval)) {
#ifdef _WIN32
      const char *url_str = ValToStrPtr(urlval)->data;
      const char *method_str = ValToStrPtr(methodval)->data;
      WCHAR wurl[2048];
      MultiByteToWideChar(CP_UTF8, 0, url_str, -1, wurl, 2048);
      URL_COMPONENTS urlComp;
      ZeroMemory(&urlComp, sizeof(urlComp));
      urlComp.dwStructSize = sizeof(urlComp);
      WCHAR hostName[512] = {0};
      WCHAR urlPath[1024] = {0};
      urlComp.lpszHostName = hostName;
      urlComp.dwHostNameLength = 512;
      urlComp.lpszUrlPath = urlPath;
      urlComp.dwUrlPathLength = 1024;
      if (WinHttpCrackUrl(wurl, (DWORD)wcslen(wurl), 0, &urlComp)) {
        HINTERNET hSession = WinHttpOpen(
            L"AKS-HttpClient/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (hSession) {
          HINTERNET hConnect =
              WinHttpConnect(hSession, hostName, urlComp.nPort, 0);
          if (hConnect) {
            DWORD flags = (urlComp.nScheme == INTERNET_SCHEME_HTTPS)
                              ? WINHTTP_FLAG_SECURE
                              : 0;
            WCHAR wmethod[32];
            MultiByteToWideChar(CP_UTF8, 0, method_str, -1, wmethod, 32);
            HINTERNET hRequest = WinHttpOpenRequest(
                hConnect, wmethod, urlPath, NULL, WINHTTP_NO_REFERER,
                WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
            if (hRequest) {
              LPCWSTR req_hdrs = WINHTTP_NO_ADDITIONAL_HEADERS;
              DWORD req_hdrs_len = 0;
              WCHAR whdrs[2048];
              if (ValKind(hdrval) == VALSTR && ValToStrPtr(hdrval) &&
                  ValToStrPtr(hdrval)->len > 0) {
                MultiByteToWideChar(CP_UTF8, 0, ValToStrPtr(hdrval)->data, -1,
                                    whdrs, 2048);
                req_hdrs = whdrs;
                req_hdrs_len = (DWORD)wcslen(whdrs);
              }
              LPVOID pdata = WINHTTP_NO_REQUEST_DATA;
              DWORD data_len = 0;
              if (ValKind(bodyval) == VALSTR && ValToStrPtr(bodyval)) {
                pdata = (LPVOID)ValToStrPtr(bodyval)->data;
                data_len = (DWORD)ValToStrPtr(bodyval)->len;
              }
              if (WinHttpSendRequest(hRequest, req_hdrs, req_hdrs_len, pdata,
                                     data_len, data_len, 0)) {
                if (WinHttpReceiveResponse(hRequest, NULL)) {
                  DWORD status = 0;
                  DWORD statusSize = sizeof(status);
                  if (WinHttpQueryHeaders(
                          hRequest,
                          WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                          WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
                          WINHTTP_NO_HEADER_INDEX)) {
                    status_code = (int)status;
                  }
                  DWORD dwSize = 0;
                  DWORD dwDownloaded = 0;
                  resp_body = (char *)malloc(1);
                  if (resp_body) {
                    resp_body[0] = '\0';
                    resp_len = 0;
                    do {
                      dwSize = 0;
                      if (!WinHttpQueryDataAvailable(hRequest, &dwSize))
                        break;
                      if (dwSize == 0)
                        break;
                      char *buf = (char *)malloc(dwSize);
                      if (buf) {
                        if (WinHttpReadData(hRequest, buf, dwSize,
                                            &dwDownloaded)) {
                          char *new_body = (char *)realloc(
                              resp_body, resp_len + dwDownloaded + 1);
                          if (new_body) {
                            resp_body = new_body;
                            memcpy(resp_body + resp_len, buf, dwDownloaded);
                            resp_len += dwDownloaded;
                            resp_body[resp_len] = '\0';
                          }
                        }
                        free(buf);
                      }
                    } while (dwSize > 0);
                  }
                }
              }
              WinHttpCloseHandle(hRequest);
            }
            WinHttpCloseHandle(hConnect);
          }
          WinHttpCloseHandle(hSession);
        }
      }
#endif
    }
    ValFree(&bodyval);
    ValFree(&hdrval);
    ValFree(&urlval);
    ValFree(&methodval);
    AKSValue res_obj = ValStruct("HttpResponse");
    StructSetFieldNative(ValToObj(res_obj), "status", ValInt(status_code));
    AKSValue body_val = resp_body ? ValStrLen(resp_body, resp_len) : ValStr("");
    StructSetFieldNative(ValToObj(res_obj), "body", body_val);
    ValFree(&body_val);
    StructSetFieldNative(ValToObj(res_obj), "ok",
                         ValBool(status_code >= 200 && status_code < 300));
    if (resp_body)
      free(resp_body);
    PUSH(res_obj);
    *stacktopptr = stacktop;
    return 1;
  }

  if (strcmp(name, "SecretAuthFetch") == 0) {
    if (argc != 5 && argc != 6) {
      fprintf(stderr, "Runtime error: SecretAuthFetch() expects 5 or 6 args (method, url, handle, header, allowed_host [, body])\n");
      return -1;
    }
    AKSValue bodyval = (argc == 6) ? POP() : ValStr("");
    AKSValue allowval = POP();
    AKSValue hdrnameval = POP();
    AKSValue hval = POP();
    AKSValue urlval = POP();
    AKSValue methodval = POP();

    int status_code = 0;
    char *resp_body = NULL;
    int resp_len = 0;
    char err_msg[192] = {0};
    char host[256] = {0};
    char path[1024] = {0};
    int port = 443;

    const char *method_s = (ValKind(methodval) == VALSTR && ValToStrPtr(methodval) && ValToStrPtr(methodval)->data) ? ValToStrPtr(methodval)->data : "";
    const char *url_s = (ValKind(urlval) == VALSTR && ValToStrPtr(urlval) && ValToStrPtr(urlval)->data) ? ValToStrPtr(urlval)->data : "";
    const char *hname_s = (ValKind(hdrnameval) == VALSTR && ValToStrPtr(hdrnameval) && ValToStrPtr(hdrnameval)->data) ? ValToStrPtr(hdrnameval)->data : "";
    const char *allow_s = (ValKind(allowval) == VALSTR && ValToStrPtr(allowval) && ValToStrPtr(allowval)->data) ? ValToStrPtr(allowval)->data : "";

    int ok = 1;
    if (ValKind(hval) != VALINT) {
      snprintf(err_msg, sizeof(err_msg), "SecretAuthFetch requires a SecretBind() handle, not a raw string");
      ok = 0;
    }
    if (ok) {
      size_t mlen = strlen(method_s);
      if (mlen == 0 || mlen >= 32) { ok = 0; snprintf(err_msg, sizeof(err_msg), "Invalid HTTP method"); }
      for (size_t i = 0; ok && i < mlen; i++) {
        char c = method_s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) { ok = 0; snprintf(err_msg, sizeof(err_msg), "Invalid HTTP method"); }
      }
    }
    if (ok) {
      size_t hlen = strlen(hname_s);
      if (hlen == 0 || hlen > 128) { ok = 0; snprintf(err_msg, sizeof(err_msg), "Invalid header name"); }
      for (size_t i = 0; ok && i < hlen; i++) {
        unsigned char c = (unsigned char)hname_s[i];
        int tok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                  strchr("!#$%&'*+-.^_`|~", (int)c) != NULL;
        if (!tok) { ok = 0; snprintf(err_msg, sizeof(err_msg), "Invalid header name character"); }
      }
      if (ok && NetIsForbiddenHeader(hname_s)) {
        ok = 0; snprintf(err_msg, sizeof(err_msg), "Forbidden framing header override");
      }
    }
    if (ok) {
      static const char pfx[] = "https://";
      for (size_t i = 0; i < 8; i++) {
        char c = url_s[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != pfx[i]) { ok = 0; snprintf(err_msg, sizeof(err_msg), "SecretAuthFetch requires an https:// URL"); break; }
      }
    }
    if (ok) {
      const char *hp = url_s + 8;
      const char *pend = hp;
      while (*pend && *pend != '/' && *pend != '?' && *pend != '#') {
        unsigned char c = (unsigned char)*pend;
        if (c <= 0x20 || c == '@' || c == '\\' || c == '%') { ok = 0; snprintf(err_msg, sizeof(err_msg), "Invalid URL authority"); break; }
        pend++;
      }
      if (ok) {
        if (*hp == '[') {
          const char *rb = (const char *)memchr(hp + 1, ']', (size_t)(pend - (hp + 1)));
          size_t hl = rb ? (size_t)(rb - (hp + 1)) : 0;
          struct in6_addr v6t;
          if (!rb || hl == 0 || hl >= sizeof(host)) { ok = 0; snprintf(err_msg, sizeof(err_msg), "Invalid IPv6 host"); }
          else {
            for (size_t i = 0; i < hl; i++) { char c = hp[1 + i]; host[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
            host[hl] = '\0';
            if (inet_pton(AF_INET6, host, &v6t) != 1) { ok = 0; snprintf(err_msg, sizeof(err_msg), "Invalid IPv6 literal"); }
            else if (rb + 1 < pend) {
              long pv = 0;
              if (rb[1] != ':' || !NetParseDigitsRange(rb + 2, pend, 1, 65535, &pv)) { ok = 0; snprintf(err_msg, sizeof(err_msg), "Invalid URL port"); }
              else port = (int)pv;
            }
          }
        } else {
          const char *colon = NULL;
          for (const char *q = hp; q < pend; q++) if (*q == ':') { colon = q; break; }
          size_t host_len = colon ? (size_t)(colon - hp) : (size_t)(pend - hp);
          if (host_len == 0 || host_len >= sizeof(host)) { ok = 0; snprintf(err_msg, sizeof(err_msg), "Invalid URL host"); }
          else {
            for (size_t i = 0; i < host_len; i++) { char c = hp[i]; host[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
            host[host_len] = '\0';
            if (!NetIsSafeHostname(host, host_len)) { ok = 0; snprintf(err_msg, sizeof(err_msg), "Invalid URL hostname"); }
            else if (colon) {
              long pv = 0;
              if (!NetParseDigitsRange(colon + 1, pend, 1, 65535, &pv)) { ok = 0; snprintf(err_msg, sizeof(err_msg), "Invalid URL port"); }
              else port = (int)pv;
            }
          }
        }
        if (ok) {
          const char *frag = strchr(pend, '#');
          size_t plen = frag ? (size_t)(frag - pend) : strlen(pend);
          for (size_t i = 0; i < plen; i++) {
            unsigned char c = (unsigned char)pend[i];
            if (c <= 0x20 || c == 0x7f || c >= 0x80) { ok = 0; snprintf(err_msg, sizeof(err_msg), "Invalid character in URL path"); break; }
          }
          if (ok) {
            if (plen == 0) { snprintf(path, sizeof(path), "/"); }
            else if (pend[0] == '?') {
              if (plen + 1 >= sizeof(path)) { ok = 0; snprintf(err_msg, sizeof(err_msg), "URL path too long"); }
              else { path[0] = '/'; memcpy(path + 1, pend, plen); path[plen + 1] = '\0'; }
            } else {
              if (plen >= sizeof(path)) { ok = 0; snprintf(err_msg, sizeof(err_msg), "URL path too long"); }
              else { memcpy(path, pend, plen); path[plen] = '\0'; }
            }
          }
        }
      }
    }
    if (ok) {
      size_t alen = strlen(allow_s);
      if (alen == 0 || alen != strlen(host)) {
        ok = 0; snprintf(err_msg, sizeof(err_msg), "URL host does not match allowed_host");
      } else {
        for (size_t i = 0; i < alen; i++) {
          char a = allow_s[i];
          if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
          if (a != host[i]) { ok = 0; snprintf(err_msg, sizeof(err_msg), "URL host does not match allowed_host"); break; }
        }
      }
    }

    uint8_t *sec_buf = NULL;
    size_t sec_len = 0;
    if (ok) {
      if (!AksSecretUnblindCopy((uint32_t)ValToInt(hval), &sec_buf, &sec_len)) {
        ok = 0; snprintf(err_msg, sizeof(err_msg), "Invalid or destroyed secret vault handle");
      } else {
        for (size_t i = 0; i < sec_len; i++) {
          if (sec_buf[i] == '\r' || sec_buf[i] == '\n' || sec_buf[i] == '\0') {
            ok = 0; snprintf(err_msg, sizeof(err_msg), "Secret value contains disallowed control byte"); break;
          }
        }
      }
    }

    if (!ok) {
      AksCapTraceEvent(task, "SecretAuthFetch", "deny", host[0] ? host : "invalid_url", err_msg);
      if (sec_buf) { AksCryptoSecureZero(sec_buf, sec_len + 1); free(sec_buf); }
    } else {
      AksCapTraceEvent(task, "SecretAuthFetch", "allow", host, "scoped_tls_header");
      size_t hdr_cap = strlen(hname_s) + 2 + sec_len + 3;
      char *hdr_line = (char *)malloc(hdr_cap);
      if (!hdr_line) {
        snprintf(err_msg, sizeof(err_msg), "Out of memory");
      } else {
        size_t hn_len = strlen(hname_s);
        memcpy(hdr_line, hname_s, hn_len);
        hdr_line[hn_len] = ':';
        hdr_line[hn_len + 1] = ' ';
        if (sec_len > 0) memcpy(hdr_line + hn_len + 2, sec_buf, sec_len);
        hdr_line[hn_len + 2 + sec_len] = '\r';
        hdr_line[hn_len + 3 + sec_len] = '\n';
        hdr_line[hn_len + 4 + sec_len] = '\0';
#ifdef _WIN32
        int is_loop_ok = (strcmp(host, "localhost") == 0 || strcmp(host, "127.0.0.1") == 0 || strcmp(host, "::1") == 0);
        if (!is_loop_ok) {
          char port_s[16]; snprintf(port_s, sizeof(port_s), "%d", port);
          struct addrinfo whints, *wai = NULL;
          memset(&whints, 0, sizeof(whints)); whints.ai_family = AF_UNSPEC; whints.ai_socktype = SOCK_STREAM;
          if (getaddrinfo(host, port_s, &whints, &wai) == 0 && wai) {
            for (struct addrinfo *cur = wai; cur; cur = cur->ai_next) {
              if (NetIsBlockedSockAddr(cur->ai_addr)) {
                snprintf(err_msg, sizeof(err_msg), "DNS resolved to blocked private or loopback address");
                break;
              }
            }
            freeaddrinfo(wai);
          }
        }
        WCHAR whost[256] = {0}, wpath[1024] = {0}, wmethod[32] = {0};
        MultiByteToWideChar(CP_UTF8, 0, host, -1, whost, 256);
        MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024);
        MultiByteToWideChar(CP_UTF8, 0, method_s, -1, wmethod, 32);
        int wlen = MultiByteToWideChar(CP_UTF8, 0, hdr_line, -1, NULL, 0);
        WCHAR *whdrs = (!err_msg[0] && wlen > 0) ? (WCHAR *)malloc((size_t)wlen * sizeof(WCHAR)) : NULL;
        if (whdrs) MultiByteToWideChar(CP_UTF8, 0, hdr_line, -1, whdrs, wlen);
        HINTERNET hSession = err_msg[0] ? NULL : WinHttpOpen(L"AKS-SecretFlow/1.3", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                         WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (hSession) {
          HINTERNET hConnect = WinHttpConnect(hSession, whost, (INTERNET_PORT)port, 0);
          if (hConnect) {
            HINTERNET hRequest = WinHttpOpenRequest(hConnect, wmethod, wpath, NULL, WINHTTP_NO_REFERER,
                                                    WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
            if (hRequest) {
              DWORD dis = WINHTTP_DISABLE_REDIRECTS;
              WinHttpSetOption(hRequest, WINHTTP_OPTION_DISABLE_FEATURE, &dis, sizeof(dis));
              LPVOID pdata = WINHTTP_NO_REQUEST_DATA;
              DWORD dlen = 0;
              if (ValKind(bodyval) == VALSTR && ValToStrPtr(bodyval) && ValToStrPtr(bodyval)->len > 0) {
                pdata = (LPVOID)ValToStrPtr(bodyval)->data;
                dlen = (DWORD)ValToStrPtr(bodyval)->len;
              }
              BOOL sent = WinHttpSendRequest(hRequest, whdrs ? whdrs : WINHTTP_NO_ADDITIONAL_HEADERS,
                                             whdrs ? (DWORD)(wlen - 1) : 0, pdata, dlen, dlen, 0);
              if (whdrs) { AksCryptoSecureZero(whdrs, (size_t)wlen * sizeof(WCHAR)); free(whdrs); whdrs = NULL; }
              if (sent && WinHttpReceiveResponse(hRequest, NULL)) {
                DWORD status = 0, ssz = sizeof(status);
                if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &ssz, WINHTTP_NO_HEADER_INDEX)) {
                  status_code = (int)status;
                }
                resp_body = (char *)malloc(1);
                if (resp_body) {
                  resp_body[0] = '\0';
                  size_t rlen_sz = 0;
                  const size_t max_resp = 16u * 1024u * 1024u;
                  DWORD dwSize = 0, dwDl = 0;
                  do {
                    if (!WinHttpQueryDataAvailable(hRequest, &dwSize) || dwSize == 0) break;
                    if (rlen_sz >= max_resp) { snprintf(err_msg, sizeof(err_msg), "Response exceeds 16 MiB limit"); break; }
                    size_t to_read = (size_t)dwSize;
                    if (to_read > max_resp - rlen_sz) to_read = max_resp - rlen_sz;
                    char *buf = (char *)malloc(to_read);
                    if (!buf) break;
                    if (WinHttpReadData(hRequest, buf, (DWORD)to_read, &dwDl) && dwDl > 0) {
                      if ((size_t)dwDl > max_resp - rlen_sz) { free(buf); snprintf(err_msg, sizeof(err_msg), "Response exceeds 16 MiB limit"); break; }
                      char *nb = (char *)realloc(resp_body, rlen_sz + (size_t)dwDl + 1);
                      if (!nb) { free(buf); break; }
                      resp_body = nb;
                      memcpy(resp_body + rlen_sz, buf, dwDl);
                      rlen_sz += (size_t)dwDl;
                      resp_body[rlen_sz] = '\0';
                    }
                    free(buf);
                  } while (dwSize > 0);
                  resp_len = (int)rlen_sz;
                }
              } else {
                snprintf(err_msg, sizeof(err_msg), "TLS request failed");
              }
              WinHttpCloseHandle(hRequest);
            }
            WinHttpCloseHandle(hConnect);
          }
          WinHttpCloseHandle(hSession);
        }
        if (whdrs) { AksCryptoSecureZero(whdrs, (size_t)wlen * sizeof(WCHAR)); free(whdrs); }
#else
        char port_s[16];
        snprintf(port_s, sizeof(port_s), "%d", port);
        struct addrinfo hints, *res_ai = NULL;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host, port_s, &hints, &res_ai) != 0 || !res_ai) {
          snprintf(err_msg, sizeof(err_msg), "DNS resolution failed");
        } else {
          int is_loop_ok = (strcmp(host, "localhost") == 0 || strcmp(host, "127.0.0.1") == 0 || strcmp(host, "::1") == 0);
          int blocked_dns = 0;
          for (struct addrinfo *cur = res_ai; cur; cur = cur->ai_next) {
            if (!is_loop_ok && NetIsBlockedSockAddr(cur->ai_addr)) {
              blocked_dns = 1;
              snprintf(err_msg, sizeof(err_msg), "DNS resolved to blocked private or loopback address");
              break;
            }
          }
          int sock = -1;
          if (!blocked_dns) {
            for (struct addrinfo *cur = res_ai; cur; cur = cur->ai_next) {
              int cand = socket(cur->ai_family, cur->ai_socktype, cur->ai_protocol);
              if (cand < 0) continue;
              struct timeval tv; tv.tv_sec = 10; tv.tv_usec = 0;
              setsockopt(cand, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
              setsockopt(cand, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
              if (connect(cand, cur->ai_addr, cur->ai_addrlen) == 0) {
                sock = cand;
                break;
              }
              close(cand);
            }
          }
          if (sock >= 0) {
            if (1) {
              int tls_id = CreateTLSContext((SOCKET)sock, 0);
              if (tls_id >= 0 && PerformTLSHandshake(tls_id, host) == 0) {
                const char *bd = (ValKind(bodyval) == VALSTR && ValToStrPtr(bodyval) && ValToStrPtr(bodyval)->data) ? ValToStrPtr(bodyval)->data : "";
                int blen = (ValKind(bodyval) == VALSTR && ValToStrPtr(bodyval)) ? ValToStrPtr(bodyval)->len : 0;
                size_t req_cap = strlen(method_s) + strlen(path) + strlen(host) + strlen(hdr_line) + (size_t)blen + 128;
                char *req = (char *)malloc(req_cap);
                if (req) {
                  int rn = snprintf(req, req_cap, "%s %s HTTP/1.1\r\nHost: %s%s%s\r\n%sContent-Length: %d\r\nConnection: close\r\n\r\n",
                                    method_s, path, strchr(host, ':') ? "[" : "", host, strchr(host, ':') ? "]" : "", hdr_line, blen);
                  if (rn > 0 && blen > 0) { memcpy(req + rn, bd, (size_t)blen); rn += blen; }
                  int sent = (rn > 0) ? TLSSendData(tls_id, req, rn) : -1;
                  AksCryptoSecureZero(req, req_cap);
                  free(req);
                  if (sent > 0) {
                    size_t raw_cap = 4096, raw_len = 0;
                    char *raw = (char *)malloc(raw_cap);
                    if (raw) {
                      for (;;) {
                        if (raw_len + 2048 >= raw_cap) {
                          if (raw_cap >= 16 * 1024 * 1024) break;
                          raw_cap *= 2;
                          char *nr = (char *)realloc(raw, raw_cap);
                          if (!nr) break;
                          raw = nr;
                        }
                        int got = TLSRecvData(tls_id, raw + raw_len, (int)(raw_cap - raw_len - 1));
                        if (got <= 0) break;
                        raw_len += (size_t)got;
                      }
                      raw[raw_len] = '\0';
                      const char *sep = strstr(raw, "\r\n\r\n");
                      size_t hdr_len = sep ? (size_t)(sep - raw) : raw_len;
                      if (strncmp(raw, "HTTP/1.", 7) == 0 && hdr_len > 12) {
                        const char *sp = strchr(raw, ' ');
                        if (sp && (size_t)(sp - raw) < hdr_len) status_code = (int)strtol(sp + 1, NULL, 10);
                      }
                      if (sep) {
                        const char *bp = sep + 4;
                        size_t bl = raw_len - (size_t)(bp - raw);
                        if (NetHeaderContainsCI(raw, hdr_len, "Transfer-Encoding", "chunked")) {
                          char *dec = NULL; size_t dlen = 0;
                          if (NetDecodeChunked(bp, bl, &dec, &dlen)) { resp_body = dec; resp_len = (int)dlen; }
                          else { snprintf(err_msg, sizeof(err_msg), "Malformed chunked response"); }
                        } else {
                          const char *clv = NetFindHeaderValueCI(raw, hdr_len, "Content-Length");
                          if (clv) {
                            char *ep = NULL;
                            unsigned long long cl = strtoull(clv, &ep, 10);
                            if (ep > clv && cl < (unsigned long long)bl) bl = (size_t)cl;
                          }
                          resp_len = (int)bl;
                          resp_body = (char *)malloc(bl + 1);
                          if (resp_body) { memcpy(resp_body, bp, bl); resp_body[bl] = '\0'; }
                        }
                      }
                      free(raw);
                    }
                  } else {
                    snprintf(err_msg, sizeof(err_msg), "TLS send failed");
                  }
                }
                TLSCloseContext(tls_id);
              } else {
                if (tls_id >= 0) TLSCloseContext(tls_id);
                snprintf(err_msg, sizeof(err_msg), "TLS handshake or certificate verification failed");
              }
            } else {
              snprintf(err_msg, sizeof(err_msg), "TCP connect failed");
            }
            close(sock);
          } else if (!err_msg[0]) {
            snprintf(err_msg, sizeof(err_msg), "TCP connect failed");
          }
          freeaddrinfo(res_ai);
        }
#endif
        AksCryptoSecureZero(hdr_line, hdr_cap);
        free(hdr_line);
      }
      if (sec_buf) { AksCryptoSecureZero(sec_buf, sec_len + 1); free(sec_buf); }
    }

    ValFree(&bodyval);
    ValFree(&allowval);
    ValFree(&hdrnameval);
    ValFree(&hval);
    ValFree(&urlval);
    ValFree(&methodval);
    AKSValue res_obj = ValStruct("HttpResponse");
    StructSetFieldNative(ValToObj(res_obj), "status", ValInt(status_code));
    AKSValue body_out = resp_body ? ValStrLen(resp_body, resp_len) : ValStr("");
    StructSetFieldNative(ValToObj(res_obj), "body", body_out);
    ValFree(&body_out);
    AKSValue err_out = ValStr(err_msg);
    StructSetFieldNative(ValToObj(res_obj), "error", err_out);
    ValFree(&err_out);
    StructSetFieldNative(ValToObj(res_obj), "ok", ValBool(status_code >= 200 && status_code < 300));
    if (resp_body) free(resp_body);
    PUSH(res_obj);
    *stacktopptr = stacktop;
    return 1;
  }

#undef PUSH
#undef POP
  return 0;
}
