// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "stdlib_os_internal.h"
#include "effect_replay.h"

int ExecuteStdlibOsExt2(VM *vm, VMTask *task, const char *name, int argc, AKSValue **stacktopptr) {
  AKSValue *stacktop = *stacktopptr;
  AKSValue *stacklimit = task->stack + (task->stackcap > 0 ? task->stackcap : MAXSTACK);
#define PUSH(val) AKS_STDLIB_PUSH(val)
#define POP() AKS_STDLIB_POP()

  if (strcmp(name, "NtpQueryC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: NtpQueryC() expects 1 arg (server)\n");
      return -1;
    }
    AKSValue SV = POP();
    const char *ntp_srv =
        (ValKind(SV) == VALSTR) ? ValToStrPtr(SV)->data : "pool.ntp.org";
    WSADATA ntp_wsa;
    WSAStartup(MAKEWORD(2, 2), &ntp_wsa);
    struct addrinfo ntp_hints;
    memset(&ntp_hints, 0, sizeof(ntp_hints));
    ntp_hints.ai_family = AF_INET;
    ntp_hints.ai_socktype = SOCK_DGRAM;
    ntp_hints.ai_protocol = IPPROTO_UDP;
    struct addrinfo *ntp_ai = NULL;
    int64_t ntp_ts = 0;
    if (getaddrinfo(ntp_srv, "123", &ntp_hints, &ntp_ai) == 0 && ntp_ai) {
      SOCKET ntp_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
      if (ntp_sock != INVALID_SOCKET) {
        int ntp_tmo_ms = 2000;
#ifdef _WIN32
        DWORD ntp_tmo = (DWORD)ntp_tmo_ms;
        setsockopt(ntp_sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ntp_tmo,
                   sizeof(ntp_tmo));
#else
        struct timeval ntp_tv;
        ntp_tv.tv_sec = ntp_tmo_ms / 1000;
        ntp_tv.tv_usec = (ntp_tmo_ms % 1000) * 1000;
        setsockopt(ntp_sock, SOL_SOCKET, SO_RCVTIMEO, &ntp_tv, sizeof(ntp_tv));
#endif
        uint8_t ntp_pkt[48] = {0};
        ntp_pkt[0] = 0x1b;
        sendto(ntp_sock, (char *)ntp_pkt, 48, 0, ntp_ai->ai_addr,
               (int)ntp_ai->ai_addrlen);
        uint8_t ntp_resp[48] = {0};
        struct sockaddr_in ntp_from;
        socklen_t ntp_flen = sizeof(ntp_from);
        if (recvfrom(ntp_sock, (char *)ntp_resp, 48, 0,
                     (struct sockaddr *)&ntp_from, &ntp_flen) >= 48) {
          uint32_t ntp_secs;
          memcpy(&ntp_secs, ntp_resp + 40, 4);
          ntp_secs = ntohl(ntp_secs);
          ntp_ts = (int64_t)ntp_secs - 2208988800LL;
        }
        closesocket(ntp_sock);
      }
      freeaddrinfo(ntp_ai);
    }
    ValFree(&SV);
    PUSH(ValInt(ntp_ts));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Socks5ConnectC") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: Socks5ConnectC() expects 3 args "
                      "(proxy_host, proxy_port, target_host:port)\n");
      return -1;
    }
    AKSValue TgV = POP(), PoV = POP(), HoV = POP();
    const char *s5_proxy =
        (ValKind(HoV) == VALSTR) ? ValToStrPtr(HoV)->data : "127.0.0.1";
    int s5_port = (int)ValToInt(PoV);
    const char *s5_tgt =
        (ValKind(TgV) == VALSTR) ? ValToStrPtr(TgV)->data : "example.com:80";
    char s5_thost[256] = {0};
    int s5_tport = 80;
    sscanf(s5_tgt, "%255[^:]:%d", s5_thost, &s5_tport);
    WSADATA s5_wsa;
    WSAStartup(MAKEWORD(2, 2), &s5_wsa);
    struct sockaddr_in s5_addr;
    memset(&s5_addr, 0, sizeof(s5_addr));
    s5_addr.sin_family = AF_INET;
    s5_addr.sin_port = htons((u_short)s5_port);
    s5_addr.sin_addr.s_addr = inet_addr(s5_proxy);
    SOCKET s5_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int s5_ok = 0;
    int64_t s5_handle = -1;
    if (s5_sock != INVALID_SOCKET) {
#ifdef _WIN32
      DWORD s5_tmo = 2000;
      setsockopt(s5_sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&s5_tmo,
                 sizeof(s5_tmo));
#else
      struct timeval s5_tv = {2, 0};
      setsockopt(s5_sock, SOL_SOCKET, SO_RCVTIMEO, &s5_tv, sizeof(s5_tv));
#endif
      if (connect(s5_sock, (struct sockaddr *)&s5_addr, sizeof(s5_addr)) == 0) {
        uint8_t s5_greet[3] = {5, 1, 0};
        send(s5_sock, (char *)s5_greet, 3, 0);
        uint8_t s5_gresp[2] = {0};
        recv(s5_sock, (char *)s5_gresp, 2, 0);
        if (s5_gresp[1] == 0) {
          uint8_t s5_req[300];
          int s5_rlen = 4;
          s5_req[0] = 5;
          s5_req[1] = 1;
          s5_req[2] = 0;
          s5_req[3] = 3;
          int s5_hnl = (int)strlen(s5_thost);
          s5_req[4] = (uint8_t)s5_hnl;
          memcpy(s5_req + 5, s5_thost, s5_hnl);
          s5_rlen = 5 + s5_hnl;
          s5_req[s5_rlen++] = (uint8_t)((s5_tport >> 8) & 0xff);
          s5_req[s5_rlen++] = (uint8_t)(s5_tport & 0xff);
          send(s5_sock, (char *)s5_req, s5_rlen, 0);
          uint8_t s5_rresp[10] = {0};
          recv(s5_sock, (char *)s5_rresp, 10, 0);
          if (s5_rresp[1] == 0) {
            s5_ok = 1;
            s5_handle = (int64_t)(uintptr_t)s5_sock;
          }
        }
      }
      if (!s5_ok)
        closesocket(s5_sock);
    }
    ValFree(&TgV);
    ValFree(&PoV);
    ValFree(&HoV);
    PUSH(s5_ok ? ValInt(s5_handle) : ValInt(-1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SmtpSendC") == 0) {
    if (argc != 5) {
      fprintf(stderr, "Runtime error: SmtpSendC() expects 5 args (host, port, "
                      "from, to, body)\n");
      return -1;
    }
    AKSValue sm_bd = POP(), sm_to = POP(), sm_fr = POP(), sm_po = POP(),
             sm_ho = POP();
    const char *sm_host =
        (ValKind(sm_ho) == VALSTR) ? ValToStrPtr(sm_ho)->data : "localhost";
    int sm_port = (int)ValToInt(sm_po);
    const char *sm_from =
        (ValKind(sm_fr) == VALSTR) ? ValToStrPtr(sm_fr)->data : "a@b.com";
    const char *sm_tostr =
        (ValKind(sm_to) == VALSTR) ? ValToStrPtr(sm_to)->data : "b@c.com";
    const char *sm_body =
        (ValKind(sm_bd) == VALSTR) ? ValToStrPtr(sm_bd)->data : "Hello";
    WSADATA sm_wsa;
    WSAStartup(MAKEWORD(2, 2), &sm_wsa);
    struct addrinfo sm_hints;
    memset(&sm_hints, 0, sizeof(sm_hints));
    sm_hints.ai_family = AF_INET;
    sm_hints.ai_socktype = SOCK_STREAM;
    sm_hints.ai_protocol = IPPROTO_TCP;
    char sm_portstr[16];
    sprintf(sm_portstr, "%d", sm_port);
    struct addrinfo *sm_ai = NULL;
    int sm_ok = 0;
    if (getaddrinfo(sm_host, sm_portstr, &sm_hints, &sm_ai) == 0 && sm_ai) {
      SOCKET sm_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
      if (sm_sock != INVALID_SOCKET) {
#ifdef _WIN32
        DWORD sm_tmo = 2000;
        setsockopt(sm_sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&sm_tmo,
                   sizeof(sm_tmo));
#else
        struct timeval sm_tv = {2, 0};
        setsockopt(sm_sock, SOL_SOCKET, SO_RCVTIMEO, &sm_tv, sizeof(sm_tv));
#endif
        if (connect(sm_sock, sm_ai->ai_addr, (int)sm_ai->ai_addrlen) == 0) {
          char sm_buf[4096] = {0};
          char sm_cmd[1024];
          recv(sm_sock, sm_buf, sizeof(sm_buf) - 1, 0);
          snprintf(sm_cmd, sizeof(sm_cmd), "EHLO localhost\r\n");
          send(sm_sock, sm_cmd, (int)strlen(sm_cmd), 0);
          recv(sm_sock, sm_buf, sizeof(sm_buf) - 1, 0);
          snprintf(sm_cmd, sizeof(sm_cmd), "MAIL FROM:<%s>\r\n", sm_from);
          send(sm_sock, sm_cmd, (int)strlen(sm_cmd), 0);
          recv(sm_sock, sm_buf, sizeof(sm_buf) - 1, 0);
          snprintf(sm_cmd, sizeof(sm_cmd), "RCPT TO:<%s>\r\n", sm_tostr);
          send(sm_sock, sm_cmd, (int)strlen(sm_cmd), 0);
          recv(sm_sock, sm_buf, sizeof(sm_buf) - 1, 0);
          send(sm_sock, "DATA\r\n", 6, 0);
          recv(sm_sock, sm_buf, sizeof(sm_buf) - 1, 0);
          send(sm_sock, sm_body, (int)strlen(sm_body), 0);
          send(sm_sock, "\r\n.\r\n", 5, 0);
          recv(sm_sock, sm_buf, sizeof(sm_buf) - 1, 0);
          sm_ok = (sm_buf[0] == '2');
          send(sm_sock, "QUIT\r\n", 6, 0);
        }
        closesocket(sm_sock);
      }
      freeaddrinfo(sm_ai);
    }
    ValFree(&sm_bd);
    ValFree(&sm_to);
    ValFree(&sm_fr);
    ValFree(&sm_po);
    ValFree(&sm_ho);
    PUSH(ValBool(sm_ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsIocpCreateC") == 0) {
#ifdef _WIN32
    HANDLE iocp = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
    PUSH(ValInt((int64_t)(uintptr_t)iocp));
#else
    AksPosixIocp *iocp = (AksPosixIocp *)calloc(1, sizeof(AksPosixIocp));
    if (iocp) {
      pthread_mutex_init(&iocp->m, NULL);
      pthread_cond_init(&iocp->c, NULL);
    }
    PUSH(ValInt((int64_t)(uintptr_t)iocp));
#endif
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsIocpPostC") == 0) {
    if (argc != 3) {
      fprintf(
          stderr,
          "Runtime error: OsIocpPostC() expects 3 args (iocp, key, data)\n");
      return -1;
    }
    AKSValue dv = POP(), kv = POP(), hv = POP();
#ifdef _WIN32
    HANDLE iocp = (HANDLE)(uintptr_t)ValToInt(hv);
    ULONG_PTR key = (ULONG_PTR)ValToInt(kv);
    DWORD data = (DWORD)ValToInt(dv);
    BOOL ok4 = PostQueuedCompletionStatus(iocp, data, key, NULL);
#else
    AksPosixIocp *iocp = (AksPosixIocp *)(uintptr_t)ValToInt(hv);
    uint64_t key = (uint64_t)ValToInt(kv);
    uint32_t data = (uint32_t)ValToInt(dv);
    BOOL ok4 = FALSE;
    if (iocp) {
      pthread_mutex_lock(&iocp->m);
      if (iocp->count < 256) {
        iocp->q[iocp->tail].key = key;
        iocp->q[iocp->tail].bytes = data;
        iocp->tail = (iocp->tail + 1) % 256;
        iocp->count++;
        pthread_cond_signal(&iocp->c);
        ok4 = TRUE;
      }
      pthread_mutex_unlock(&iocp->m);
    }
#endif
    ValFree(&dv);
    ValFree(&kv);
    ValFree(&hv);
    PUSH(ValBool(ok4));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsIocpGetC") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: OsIocpGetC() expects 2 args (iocp, timeout_ms)\n");
      return -1;
    }
    AKSValue tmv = POP(), hv = POP();
    BOOL ok5 = FALSE;
    uint64_t key2 = 0;
    uint32_t nbytes = 0;
#ifdef _WIN32
    HANDLE iocp = (HANDLE)(uintptr_t)ValToInt(hv);
    DWORD tmo = (DWORD)ValToInt(tmv);
    DWORD wn = 0;
    ULONG_PTR wk = 0;
    OVERLAPPED *ov = NULL;
    ok5 = GetQueuedCompletionStatus(iocp, &wn, &wk, &ov, tmo);
    key2 = (uint64_t)wk;
    nbytes = (uint32_t)wn;
#else
    AksPosixIocp *iocp = (AksPosixIocp *)(uintptr_t)ValToInt(hv);
    int64_t tmo = ValToInt(tmv);
    if (iocp) {
      pthread_mutex_lock(&iocp->m);
      if (iocp->count == 0 && tmo != 0) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += tmo / 1000;
        ts.tv_nsec += (tmo % 1000) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) {
          ts.tv_sec++;
          ts.tv_nsec -= 1000000000L;
        }
        int rc = 0;
        while (iocp->count == 0 && rc == 0)
          rc = pthread_cond_timedwait(&iocp->c, &iocp->m, &ts);
      }
      if (iocp->count > 0) {
        key2 = iocp->q[iocp->head].key;
        nbytes = iocp->q[iocp->head].bytes;
        iocp->head = (iocp->head + 1) % 256;
        iocp->count--;
        ok5 = TRUE;
      }
      pthread_mutex_unlock(&iocp->m);
    }
#endif
    AKSValue iocp_r = ValStruct("IocpResult");
    AKSStruct *iocp_s = ValToObj(iocp_r);
    iocp_s->fieldnames = malloc(3 * sizeof(char *));
    iocp_s->fieldvals = malloc(3 * sizeof(AKSValue));
    iocp_s->fieldnames[0] = strdup("ok");
    iocp_s->fieldvals[0] = ValBool(ok5);
    iocp_s->fieldnames[1] = strdup("key");
    iocp_s->fieldvals[1] = ValInt((int64_t)key2);
    iocp_s->fieldnames[2] = strdup("bytes");
    iocp_s->fieldvals[2] = ValInt((int64_t)nbytes);
    iocp_s->fieldcount = 3;
    ValFree(&tmv);
    ValFree(&hv);
    PUSH(iocp_r);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "StackUnwinderC") == 0) {
    void *frames[64];
#ifdef _WIN32
    int nframes = (int)RtlCaptureStackBackTrace(0, 64, frames, NULL);
#elif defined(__GLIBC__) || defined(__APPLE__)
    int nframes = backtrace(frames, 64);
#else
    int nframes = 0;
#endif
    AKSValue fu_arr = ValArr(nframes > 0 ? nframes : 1);
    AKSArray *fu_a = ValToArr(fu_arr);
    for (int i = 0; i < nframes; i++)
      AksArrPush(fu_a, ValInt((int64_t)(uintptr_t)frames[i]));
    PUSH(fu_arr);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "WavFileParseC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: WavFileParseC() expects 1 arg (path)\n");
      return -1;
    }
    AKSValue PV = POP();
    const char *wv_path = (ValKind(PV) == VALSTR) ? ValToStrPtr(PV)->data : "";
    FILE *wv_f = fopen(wv_path, "rb");
    AKSValue wv_res = ValNull();
    if (wv_f) {
      uint8_t wv_hdr[44];
      int wv_r = (int)fread(wv_hdr, 1, 44, wv_f);
      if (wv_r == 44 && memcmp(wv_hdr, "RIFF", 4) == 0 &&
          memcmp(wv_hdr + 8, "WAVE", 4) == 0) {
        uint16_t wv_ch, wv_bits;
        uint32_t wv_sr, wv_br, wv_block;
        memcpy(&wv_ch, wv_hdr + 22, 2);
        memcpy(&wv_sr, wv_hdr + 24, 4);
        memcpy(&wv_br, wv_hdr + 28, 4);
        memcpy(&wv_block, wv_hdr + 32, 2);
        memcpy(&wv_bits, wv_hdr + 34, 2);
        uint32_t wv_datasz = 0;
        memcpy(&wv_datasz, wv_hdr + 40, 4);
        wv_res = ValStruct("WavFile");
        AKSStruct *wv_s = ValToObj(wv_res);
        wv_s->fieldnames = malloc(5 * sizeof(char *));
        wv_s->fieldvals = malloc(5 * sizeof(AKSValue));
        wv_s->fieldnames[0] = strdup("channels");
        wv_s->fieldvals[0] = ValInt(wv_ch);
        wv_s->fieldnames[1] = strdup("sample_rate");
        wv_s->fieldvals[1] = ValInt(wv_sr);
        wv_s->fieldnames[2] = strdup("bit_depth");
        wv_s->fieldvals[2] = ValInt(wv_bits);
        wv_s->fieldnames[3] = strdup("data_size");
        wv_s->fieldvals[3] = ValInt(wv_datasz);
        wv_s->fieldnames[4] = strdup("byte_rate");
        wv_s->fieldvals[4] = ValInt(wv_br);
        wv_s->fieldcount = 5;
      }
      fclose(wv_f);
    }
    ValFree(&PV);
    PUSH(wv_res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "BmpFileParseC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: BmpFileParseC() expects 1 arg (path)\n");
      return -1;
    }
    AKSValue PV = POP();
    const char *bmp_path = (ValKind(PV) == VALSTR) ? ValToStrPtr(PV)->data : "";
    FILE *bmp_f = fopen(bmp_path, "rb");
    AKSValue bmp_res = ValNull();
    if (bmp_f) {
      uint8_t bmp_hdr[54];
      int bmp_r = (int)fread(bmp_hdr, 1, 54, bmp_f);
      if (bmp_r == 54 && bmp_hdr[0] == 'B' && bmp_hdr[1] == 'M') {
        uint32_t bmp_w, bmp_h, bmp_off;
        uint16_t bmp_bpp;
        memcpy(&bmp_off, bmp_hdr + 10, 4);
        memcpy(&bmp_w, bmp_hdr + 18, 4);
        memcpy(&bmp_h, bmp_hdr + 22, 4);
        memcpy(&bmp_bpp, bmp_hdr + 28, 2);
        bmp_res = ValStruct("BmpFile");
        AKSStruct *bmp_s = ValToObj(bmp_res);
        bmp_s->fieldnames = malloc(4 * sizeof(char *));
        bmp_s->fieldvals = malloc(4 * sizeof(AKSValue));
        bmp_s->fieldnames[0] = strdup("width");
        bmp_s->fieldvals[0] = ValInt(bmp_w);
        bmp_s->fieldnames[1] = strdup("height");
        bmp_s->fieldvals[1] = ValInt(bmp_h);
        bmp_s->fieldnames[2] = strdup("bpp");
        bmp_s->fieldvals[2] = ValInt(bmp_bpp);
        bmp_s->fieldnames[3] = strdup("data_off");
        bmp_s->fieldvals[3] = ValInt(bmp_off);
        bmp_s->fieldcount = 4;
      }
      fclose(bmp_f);
    }
    ValFree(&PV);
    PUSH(bmp_res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "NtfsAdsWriteC") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: NtfsAdsWriteC() expects 3 args (file, "
                      "stream, data)\n");
      return -1;
    }
    AKSValue dv2 = POP(), sv2 = POP(), fv2 = POP();
    int ads_ok = 0;
#ifdef _WIN32
    const char *ads_f = (ValKind(fv2) == VALSTR) ? ValToStrPtr(fv2)->data : "";
    const char *ads_s =
        (ValKind(sv2) == VALSTR) ? ValToStrPtr(sv2)->data : "default";
    const char *ads_d = (ValKind(dv2) == VALSTR) ? ValToStrPtr(dv2)->data : "";
    int ads_dl = (ValKind(dv2) == VALSTR) ? ValToStrPtr(dv2)->len : 0;
    char ads_path[MAX_PATH * 2];
    snprintf(ads_path, sizeof(ads_path), "%s:%s", ads_f, ads_s);
    HANDLE ads_h = CreateFileA(ads_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, NULL);
    if (ads_h != INVALID_HANDLE_VALUE) {
      DWORD ads_wr = 0;
      ads_ok = WriteFile(ads_h, (LPCVOID)ads_d, (DWORD)ads_dl, &ads_wr, NULL);
      CloseHandle(ads_h);
    }
#endif
    ValFree(&dv2);
    ValFree(&sv2);
    ValFree(&fv2);
    PUSH(ValBool(ads_ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "NtfsAdsReadC") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: NtfsAdsReadC() expects 2 args (file, stream)\n");
      return -1;
    }
    AKSValue sv3 = POP(), fv3 = POP();
    AKSValue ads_res2 = ValNull();
#ifdef _WIN32
    const char *ads_f2 = (ValKind(fv3) == VALSTR) ? ValToStrPtr(fv3)->data : "";
    const char *ads_s2 =
        (ValKind(sv3) == VALSTR) ? ValToStrPtr(sv3)->data : "default";
    char ads_path2[MAX_PATH * 2];
    snprintf(ads_path2, sizeof(ads_path2), "%s:%s", ads_f2, ads_s2);
    HANDLE ads_h2 = CreateFileA(ads_path2, GENERIC_READ, FILE_SHARE_READ, NULL,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (ads_h2 != INVALID_HANDLE_VALUE) {
      LARGE_INTEGER ads_sz2;
      GetFileSizeEx(ads_h2, &ads_sz2);
      if (ads_sz2.QuadPart > 0 && ads_sz2.QuadPart < 1048576) {
        char *ads_buf = (char *)malloc((size_t)ads_sz2.QuadPart + 1);
        DWORD ads_rd = 0;
        if (ReadFile(ads_h2, ads_buf, (DWORD)ads_sz2.QuadPart, &ads_rd, NULL)) {
          ads_buf[ads_rd] = 0;
          ads_res2 = ValStrLen(ads_buf, (int)ads_rd);
        }
        free(ads_buf);
      }
      CloseHandle(ads_h2);
    }
#endif
    ValFree(&sv3);
    ValFree(&fv3);
    PUSH(ads_res2);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "GdiBitmapCreateC") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: GdiBitmapCreateC() expects 2 args (w, h)\n");
      return -1;
    }
    AKSValue hv2 = POP(), wv = POP();
    int gdi_w = (int)ValToInt(wv), gdi_h = (int)ValToInt(hv2);
    if (gdi_w <= 0)
      gdi_w = 1;
    if (gdi_h <= 0)
      gdi_h = 1;
#ifdef _WIN32
    BITMAPINFO gdi_bmi;
    memset(&gdi_bmi, 0, sizeof(gdi_bmi));
    gdi_bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    gdi_bmi.bmiHeader.biWidth = gdi_w;
    gdi_bmi.bmiHeader.biHeight = -gdi_h;
    gdi_bmi.bmiHeader.biPlanes = 1;
    gdi_bmi.bmiHeader.biBitCount = 32;
    gdi_bmi.bmiHeader.biCompression = BI_RGB;
    void *gdi_bits = NULL;
    HDC gdi_dc = CreateCompatibleDC(NULL);
    HBITMAP gdi_bmp =
        CreateDIBSection(gdi_dc, &gdi_bmi, DIB_RGB_COLORS, &gdi_bits, NULL, 0);
#else
    void *gdi_bmp = calloc((size_t)gdi_w * (size_t)gdi_h * 4, 1);
    void *gdi_dc = NULL;
#endif
    AKSValue gdi_res = ValStruct("GdiBitmap");
    AKSStruct *gdi_s = ValToObj(gdi_res);
    gdi_s->fieldnames = malloc(4 * sizeof(char *));
    gdi_s->fieldvals = malloc(4 * sizeof(AKSValue));
    gdi_s->fieldnames[0] = strdup("w");
    gdi_s->fieldvals[0] = ValInt(gdi_w);
    gdi_s->fieldnames[1] = strdup("h");
    gdi_s->fieldvals[1] = ValInt(gdi_h);
    gdi_s->fieldnames[2] = strdup("hbmp");
    gdi_s->fieldvals[2] = ValInt((int64_t)(uintptr_t)gdi_bmp);
    gdi_s->fieldnames[3] = strdup("hdc");
    gdi_s->fieldvals[3] = ValInt((int64_t)(uintptr_t)gdi_dc);
    gdi_s->fieldcount = 4;
    ValFree(&hv2);
    ValFree(&wv);
    PUSH(gdi_res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "GdiBitmapSetPixelC") == 0) {
    if (argc != 4) {
      fprintf(stderr, "Runtime error: GdiBitmapSetPixelC() expects 4 args "
                      "(bmp, x, y, color)\n");
      return -1;
    }
    AKSValue cv = POP(), yv = POP(), xv = POP(), bv = POP();
    AKSStruct *gdi_s2 = ValToObj(bv);
#ifdef _WIN32
    HDC gdi_dc2 = (HDC)(uintptr_t)ValToInt(gdi_s2->fieldvals[3]);
    HGDIOBJ gdi_old = SelectObject(
        gdi_dc2, (HGDIOBJ)(uintptr_t)ValToInt(gdi_s2->fieldvals[2]));
    SetPixel(gdi_dc2, (int)ValToInt(xv), (int)ValToInt(yv),
             (COLORREF)ValToInt(cv));
    SelectObject(gdi_dc2, gdi_old);
#else
    int px = (int)ValToInt(xv), py = (int)ValToInt(yv);
    int w = (int)ValToInt(gdi_s2->fieldvals[0]), h = (int)ValToInt(gdi_s2->fieldvals[1]);
    uint8_t *buf = (uint8_t *)(uintptr_t)ValToInt(gdi_s2->fieldvals[2]);
    if (buf && px >= 0 && px < w && py >= 0 && py < h) {
      uint32_t cval = (uint32_t)ValToInt(cv);
      uint8_t *ppx = buf + (py * w + px) * 4;
      ppx[0] = (uint8_t)(cval & 0xFF);
      ppx[1] = (uint8_t)((cval >> 8) & 0xFF);
      ppx[2] = (uint8_t)((cval >> 16) & 0xFF);
      ppx[3] = 255;
    }
#endif
    ValFree(&cv);
    ValFree(&yv);
    ValFree(&xv);
    PUSH(bv);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "GdiBitmapSaveC") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: GdiBitmapSaveC() expects 2 args (bmp, path)\n");
      return -1;
    }
    AKSValue pv4 = POP(), bv = POP();
    const char *gdi_path =
        (ValKind(pv4) == VALSTR) ? ValToStrPtr(pv4)->data : "out.bmp";
    AKSStruct *gdi_s3 = ValToObj(bv);
    int gdi_w3 = (int)ValToInt(gdi_s3->fieldvals[0]),
        gdi_h3 = (int)ValToInt(gdi_s3->fieldvals[1]);
    int gdi_stride = ((gdi_w3 * 3 + 3) / 4) * 4;
    int gdi_fsz = 54 + gdi_stride * gdi_h3;
    uint8_t *gdi_data = calloc(gdi_fsz, 1);
    gdi_data[0] = 'B';
    gdi_data[1] = 'M';
    *(uint32_t *)(gdi_data + 2) = (uint32_t)gdi_fsz;
    *(uint32_t *)(gdi_data + 10) = 54;
    *(uint32_t *)(gdi_data + 14) = 40;
    *(int32_t *)(gdi_data + 18) = gdi_w3;
    *(int32_t *)(gdi_data + 22) = -gdi_h3;
    *(uint16_t *)(gdi_data + 26) = 1;
    *(uint16_t *)(gdi_data + 28) = 24;
    *(uint32_t *)(gdi_data + 34) = (uint32_t)(gdi_stride * gdi_h3);
#ifdef _WIN32
    HBITMAP gdi_hbmp = (HBITMAP)(uintptr_t)ValToInt(gdi_s3->fieldvals[2]);
    BITMAP gdi_bm;
    GetObject(gdi_hbmp, sizeof(gdi_bm), &gdi_bm);
    HDC gdi_dc3 = (HDC)(uintptr_t)ValToInt(gdi_s3->fieldvals[3]);
    BITMAPINFO gdi_bi2;
    memset(&gdi_bi2, 0, sizeof(gdi_bi2));
    gdi_bi2.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    gdi_bi2.bmiHeader.biWidth = gdi_w3;
    gdi_bi2.bmiHeader.biHeight = gdi_h3;
    gdi_bi2.bmiHeader.biPlanes = 1;
    gdi_bi2.bmiHeader.biBitCount = 24;
    gdi_bi2.bmiHeader.biCompression = BI_RGB;
    GetDIBits(gdi_dc3, gdi_hbmp, 0, (UINT)gdi_h3, gdi_data + 54, &gdi_bi2,
              DIB_RGB_COLORS);
#else
    uint8_t *srcbuf = (uint8_t *)(uintptr_t)ValToInt(gdi_s3->fieldvals[2]);
    if (srcbuf) {
      for (int y = 0; y < gdi_h3; y++) {
        for (int x = 0; x < gdi_w3; x++) {
          uint8_t *sp = srcbuf + (y * gdi_w3 + x) * 4;
          uint8_t *dp = gdi_data + 54 + y * gdi_stride + x * 3;
          dp[0] = sp[2]; dp[1] = sp[1]; dp[2] = sp[0];
        }
      }
    }
#endif
    FILE *gdi_fp = fopen(gdi_path, "wb");
    int gdi_ok = 0;
    if (gdi_fp) {
      fwrite(gdi_data, 1, (size_t)gdi_fsz, gdi_fp);
      fclose(gdi_fp);
      gdi_ok = 1;
    }
    free(gdi_data);
    ValFree(&pv4);
    ValFree(&bv);
    PUSH(ValBool(gdi_ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "PdbSymbolResolveC") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: PdbSymbolResolveC() expects 1 arg (addr)\n");
      return -1;
    }
    AKSValue AV7 = POP();
    uint64_t pdb_addr = (uint64_t)ValToInt(AV7);
    ValFree(&AV7);
    char pdb_name[256] = "?";
#ifdef _WIN32
    HANDLE pdb_proc = GetCurrentProcess();
    SymInitialize(pdb_proc, NULL, TRUE);
    char pdb_buf[sizeof(SYMBOL_INFO) + 256];
    SYMBOL_INFO *pdb_sym = (SYMBOL_INFO *)pdb_buf;
    pdb_sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    pdb_sym->MaxNameLen = 255;
    DWORD64 pdb_disp = 0;
    if (SymFromAddr(pdb_proc, (DWORD64)pdb_addr, &pdb_disp, pdb_sym))
      strncpy(pdb_name, pdb_sym->Name, 255);
#else
    Dl_info dli;
    if (dladdr((void *)(uintptr_t)pdb_addr, &dli) && dli.dli_sname) {
      snprintf(pdb_name, sizeof(pdb_name), "%s", dli.dli_sname);
    }
#endif
    PUSH(ValStr(pdb_name));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "EtwEmitC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: EtwEmitC() expects 2 args "
                      "(provider_guid_str, message)\n");
      return -1;
    }
    AKSValue mv = POP(), gv = POP();
#ifdef _WIN32
    REGHANDLE etw_h = 0;
    GUID etw_guid = {0x12345678,
                     0x1234,
                     0x1234,
                     {0x12, 0x34, 0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc}};
    EventRegister(&etw_guid, NULL, NULL, &etw_h);
    if (ValKind(mv) == VALSTR) {
      EVENT_DESCRIPTOR etw_ed;
      memset(&etw_ed, 0, sizeof(etw_ed));
      etw_ed.Id = 1;
      etw_ed.Level = 4;
      EventWrite(etw_h, &etw_ed, 0, NULL);
    }
    EventUnregister(etw_h);
#endif
    ValFree(&mv);
    ValFree(&gv);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "PdhQueryC") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: PdhQueryC() expects 1 arg (counter_path)\n");
      return -1;
    }
    AKSValue CV2 = POP();
    double pdh_val = 0.0;
#ifdef _WIN32
    const char *pdh_path = (ValKind(CV2) == VALSTR)
                               ? ValToStrPtr(CV2)->data
                               : "\\Processor(_Total)\\% Processor Time";
    PDH_HQUERY pdh_q = NULL;
    PDH_HCOUNTER pdh_c = NULL;
    if (PdhOpenQuery(NULL, 0, &pdh_q) == ERROR_SUCCESS) {
      if (PdhAddCounterA(pdh_q, pdh_path, 0, &pdh_c) == ERROR_SUCCESS) {
        PdhCollectQueryData(pdh_q);
        Sleep(100);
        PdhCollectQueryData(pdh_q);
        PDH_FMT_COUNTERVALUE pdh_fv;
        memset(&pdh_fv, 0, sizeof(pdh_fv));
        if (PdhGetFormattedCounterValue(pdh_c, PDH_FMT_DOUBLE, NULL, &pdh_fv) ==
            ERROR_SUCCESS)
          pdh_val = pdh_fv.doubleValue;
      }
      PdhCloseQuery(pdh_q);
    }
#endif
    ValFree(&CV2);
    PUSH(ValFloat(pdh_val));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ShmRingNewC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: ShmRingNewC() expects 2 args (name, "
                      "capacity_bytes)\n");
      return -1;
    }
    AKSValue cv = POP(), nv = POP();
    const char *rname =
        (ValKind(nv) == VALSTR) ? ValToStrPtr(nv)->data : "aks_shm_ring";
    uint64_t cap = (uint64_t)ValToInt(cv);
    if (cap < 64)
      cap = 64;
    size_t total_sz = sizeof(ShmRingHdr) + cap;
    void *view = NULL;
    int is_creator = 0;
#ifdef _WIN32
    HANDLE hMap = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE,
                                     0, (DWORD)total_sz, rname);
    if (hMap) {
      if (GetLastError() != ERROR_ALREADY_EXISTS)
        is_creator = 1;
      view = MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    }
#else
    char shm_path[256];
    snprintf(shm_path, sizeof(shm_path), "/%s", (rname[0] == '/') ? rname + 1 : rname);
    int shm_fd = shm_open(shm_path, O_CREAT | O_RDWR, 0666);
    HANDLE hMap = NULL;
    if (shm_fd >= 0) {
      struct stat shm_st;
      if (fstat(shm_fd, &shm_st) == 0 && (size_t)shm_st.st_size < total_sz) {
        if (ftruncate(shm_fd, (off_t)total_sz) == 0)
          is_creator = 1;
      }
      view = mmap(NULL, total_sz, PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
      if (view == MAP_FAILED)
        view = NULL;
      hMap = (HANDLE)(uintptr_t)(shm_fd + 1);
    }
#endif
    if (view && is_creator) {
      ShmRingHdr *hdr = (ShmRingHdr *)view;
      hdr->head = 0;
      hdr->tail = 0;
      hdr->capacity = cap;
    }
    AKSValue sval = ValStruct("ShmRing");
    AKSStruct *s = ValToObj(sval);
    s->fieldnames = malloc(4 * sizeof(char *));
    s->fieldvals = malloc(4 * sizeof(AKSValue));
    s->fieldnames[0] = strdup("name");
    s->fieldvals[0] = ValStr(rname);
    s->fieldnames[1] = strdup("capacity");
    s->fieldvals[1] = ValInt((int64_t)cap);
    s->fieldnames[2] = strdup("hmap");
    s->fieldvals[2] = ValInt((int64_t)(uintptr_t)hMap);
    s->fieldnames[3] = strdup("view");
    s->fieldvals[3] = ValInt((int64_t)(uintptr_t)view);
    s->fieldcount = 4;
    ValFree(&cv);
    ValFree(&nv);
    PUSH(sval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ShmRingPushC") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: ShmRingPushC() expects 2 args (shm, data_str)\n");
      return -1;
    }
    AKSValue dv = POP(), sv = POP();
    AKSStruct *s = ValToObj(sv);
    void *view = (void *)(uintptr_t)ValToInt(s->fieldvals[3]);
    int pushed = 0;
    if (view && ValKind(dv) == VALSTR) {
      ShmRingHdr *hdr = (ShmRingHdr *)view;
      uint8_t *buf = (uint8_t *)(hdr + 1);
      const char *src = ValToStrPtr(dv)->data;
      uint32_t len = (uint32_t)ValToStrPtr(dv)->len;
      uint64_t cap = hdr->capacity;
      uint64_t head = hdr->head;
      uint64_t tail = hdr->tail;
      uint64_t used = tail - head;
      if (cap - used >= len + 4) {
        uint8_t lb[4];
        memcpy(lb, &len, 4);
        for (int i = 0; i < 4; i++) {
          buf[(tail + i) % cap] = lb[i];
        }
        for (uint32_t i = 0; i < len; i++) {
          buf[(tail + 4 + i) % cap] = (uint8_t)src[i];
        }
        MemoryBarrier();
        hdr->tail = tail + len + 4;
        pushed = 1;
      }
    }
    ValFree(&dv);
    ValFree(&sv);
    PUSH(ValBool(pushed));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ShmRingPopC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ShmRingPopC() expects 1 arg (shm)\n");
      return -1;
    }
    AKSValue sv = POP();
    AKSStruct *s = ValToObj(sv);
    void *view = (void *)(uintptr_t)ValToInt(s->fieldvals[3]);
    AKSValue res = ValNull();
    if (view) {
      ShmRingHdr *hdr = (ShmRingHdr *)view;
      uint8_t *buf = (uint8_t *)(hdr + 1);
      uint64_t cap = hdr->capacity;
      uint64_t head = hdr->head;
      uint64_t tail = hdr->tail;
      if (tail > head && (tail - head) >= 4) {
        uint8_t lb[4];
        for (int i = 0; i < 4; i++) {
          lb[i] = buf[(head + i) % cap];
        }
        uint32_t len = 0;
        memcpy(&len, lb, 4);
        if ((tail - head) >= len + 4) {
          char *out = malloc(len + 1);
          if (out) {
            for (uint32_t i = 0; i < len; i++) {
              out[i] = (char)buf[(head + 4 + i) % cap];
            }
            out[len] = '\0';
            MemoryBarrier();
            hdr->head = head + len + 4;
            res = ValStrLen(out, (int)len);
            free(out);
          }
        }
      }
    }
    ValFree(&sv);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ShmRingAvailableC") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: ShmRingAvailableC() expects 1 arg (shm)\n");
      return -1;
    }
    AKSValue sv = POP();
    AKSStruct *s = ValToObj(sv);
    void *view = (void *)(uintptr_t)ValToInt(s->fieldvals[3]);
    int64_t avail = 0;
    if (view) {
      ShmRingHdr *hdr = (ShmRingHdr *)view;
      avail = (int64_t)(hdr->tail - hdr->head);
      if (avail < 0)
        avail = 0;
    }
    ValFree(&sv);
    PUSH(ValInt(avail));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ShmRingCloseC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ShmRingCloseC() expects 1 arg (shm)\n");
      return -1;
    }
    AKSValue sv = POP();
    AKSStruct *s = ValToObj(sv);
    HANDLE hMap = (HANDLE)(uintptr_t)ValToInt(s->fieldvals[2]);
    void *view = (void *)(uintptr_t)ValToInt(s->fieldvals[3]);
#ifdef _WIN32
    if (view)
      UnmapViewOfFile(view);
    if (hMap && hMap != INVALID_HANDLE_VALUE)
      CloseHandle(hMap);
#else
    if (view) {
      ShmRingHdr *hdr = (ShmRingHdr *)view;
      munmap(view, sizeof(ShmRingHdr) + (size_t)hdr->capacity);
    }
    int shm_fd = (int)((intptr_t)hMap) - 1;
    if (shm_fd >= 0)
      close(shm_fd);
#endif
    s->fieldvals[2] = ValInt(0);
    s->fieldvals[3] = ValInt(0);
    ValFree(&sv);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ShmOpen") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: ShmOpen() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue sizeval = POP();
    AKSValue nameval = POP();
    if (ValKind(nameval) != VALSTR || ValKind(sizeval) != VALINT) {
      fprintf(stderr,
              "Runtime error: ShmOpen() arguments must be (string, int)\n");
      ValFree(&nameval);
      ValFree(&sizeval);
      return -1;
    }
    const char *shmname = ValToStrPtr(nameval)->data;
    int64_t shmsize = ValToInt(sizeval);

#ifdef _WIN32
    HANDLE hMapFile = CreateFileMappingA(
        INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, (DWORD)shmsize, shmname);
    if (hMapFile == NULL) {
      hMapFile = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, shmname);
    }
    if (hMapFile == NULL) {
      PUSH(ValNull());
      ValFree(&nameval);
      ValFree(&sizeval);
      *stacktopptr = stacktop;
      return 1;
    }
    void *pBuf = MapViewOfFile(hMapFile, FILE_MAP_ALL_ACCESS, 0, 0, shmsize);
    if (pBuf == NULL) {
      CloseHandle(hMapFile);
      PUSH(ValNull());
      ValFree(&nameval);
      ValFree(&sizeval);
      *stacktopptr = stacktop;
      return 1;
    }

    AKSValue arrelems = ValArr(3);
    ValToArr(arrelems)->items[0] = ValInt((int64_t)pBuf);
    ValToArr(arrelems)->items[1] = ValInt((int64_t)hMapFile);
    ValToArr(arrelems)->items[2] = ValInt(shmsize);
    ValToArr(arrelems)->count = 3;

    PUSH(arrelems);
#else
    char shm_path[256];
    if (shmname[0] == '/') {
      strncpy(shm_path, shmname, sizeof(shm_path) - 1);
    } else {
      snprintf(shm_path, sizeof(shm_path), "/%s", shmname);
    }
    shm_path[sizeof(shm_path) - 1] = '\0';
    int fd = shm_open(shm_path, O_RDWR | O_CREAT, 0666);
    if (fd < 0) {
      fd = shm_open(shm_path, O_RDWR, 0666);
    }
    if (fd < 0) {
      PUSH(ValNull());
      ValFree(&nameval);
      ValFree(&sizeval);
      *stacktopptr = stacktop;
      return 1;
    }
    if (ftruncate(fd, shmsize) != 0) {
      close(fd);
      PUSH(ValNull());
      ValFree(&nameval);
      ValFree(&sizeval);
      *stacktopptr = stacktop;
      return 1;
    }
    void *pBuf = mmap(NULL, shmsize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (pBuf == MAP_FAILED) {
      PUSH(ValNull());
      ValFree(&nameval);
      ValFree(&sizeval);
      *stacktopptr = stacktop;
      return 1;
    }

    AKSValue arrelems = ValArr(3);
    ValToArr(arrelems)->items[0] = ValInt((int64_t)(uintptr_t)pBuf);
    ValToArr(arrelems)->items[1] = ValInt(-1);
    ValToArr(arrelems)->items[2] = ValInt(shmsize);
    ValToArr(arrelems)->count = 3;

    PUSH(arrelems);
#endif
    ValFree(&nameval);
    ValFree(&sizeval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ShmWrite") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: ShmWrite() expects 3 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue dataval = POP();
    AKSValue offsetval = POP();
    AKSValue shmval = POP();

    if (ValKind(shmval) != VALARR || ValToArr(shmval)->count < 3 ||
        ValKind(offsetval) != VALINT || ValKind(dataval) != VALSTR) {
      fprintf(
          stderr,
          "Runtime error: ShmWrite() arguments must be (array, int, string)\n");
      ValFree(&shmval);
      ValFree(&offsetval);
      ValFree(&dataval);
      return -1;
    }

    void *pBuf = (void *)ValToInt(ValToArr(shmval)->items[0]);
    int64_t maxsize = ValToInt(ValToArr(shmval)->items[2]);
    int64_t offset = ValToInt(offsetval);
    const char *data = ValToStrPtr(dataval)->data;
    size_t len = ValToStrPtr(dataval)->len;

    if (offset + len > (size_t)maxsize) {
      len = (size_t)(maxsize - offset);
    }
    if (len > 0) {
      memcpy((char *)pBuf + offset, data, len);
    }

    PUSH(ValInt(len));
    ValFree(&shmval);
    ValFree(&offsetval);
    ValFree(&dataval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ShmRead") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: ShmRead() expects 3 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue sizeval = POP();
    AKSValue offsetval = POP();
    AKSValue shmval = POP();

    if (ValKind(shmval) != VALARR || ValToArr(shmval)->count < 3 ||
        ValKind(offsetval) != VALINT || ValKind(sizeval) != VALINT) {
      fprintf(stderr,
              "Runtime error: ShmRead() arguments must be (array, int, int)\n");
      ValFree(&shmval);
      ValFree(&offsetval);
      ValFree(&sizeval);
      return -1;
    }

    void *pBuf = (void *)ValToInt(ValToArr(shmval)->items[0]);
    int64_t maxsize = ValToInt(ValToArr(shmval)->items[2]);
    int64_t offset = ValToInt(offsetval);
    int64_t size = ValToInt(sizeval);

    if (offset + size > maxsize) {
      size = maxsize - offset;
    }
    if (size < 0)
      size = 0;

    char *buf = malloc(size + 1);
    if (size > 0) {
      memcpy(buf, (char *)pBuf + offset, size);
    }
    buf[size] = '\0';

    PUSH(ValStr(buf));
    free(buf);
    ValFree(&shmval);
    ValFree(&offsetval);
    ValFree(&sizeval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ShmClose") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ShmClose() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue shmval = POP();
    if (ValKind(shmval) == VALARR && ValToArr(shmval)->count >= 3) {
      void *pBuf = (void *)(uintptr_t)ValToInt(ValToArr(shmval)->items[0]);
#ifdef _WIN32
      HANDLE hMapFile = (HANDLE)ValToInt(ValToArr(shmval)->items[1]);
      UnmapViewOfFile(pBuf);
      CloseHandle(hMapFile);
#else
      int64_t shmsize = ValToInt(ValToArr(shmval)->items[2]);
      munmap(pBuf, shmsize);
#endif
    }
    PUSH(ValNull());
    ValFree(&shmval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "html") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: html() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: html() argument must be a string\n");
      ValFree(&arg);
      return -1;
    }
    const char *src = ValToStrPtr(arg)->data;
    size_t newlen = 0;
    for (int i = 0; src[i] != '\0'; i++) {
      if (src[i] == '<')
        newlen += 4;
      else if (src[i] == '>')
        newlen += 4;
      else if (src[i] == '&')
        newlen += 5;
      else if (src[i] == '"')
        newlen += 6;
      else if (src[i] == '\'')
        newlen += 6;
      else
        newlen++;
    }
    char *dest = malloc(newlen + 1);
    size_t d = 0;
    for (int i = 0; src[i] != '\0'; i++) {
      if (src[i] == '<') {
        strcpy(dest + d, "&lt;");
        d += 4;
      } else if (src[i] == '>') {
        strcpy(dest + d, "&gt;");
        d += 4;
      } else if (src[i] == '&') {
        strcpy(dest + d, "&amp;");
        d += 5;
      } else if (src[i] == '"') {
        strcpy(dest + d, "&quot;");
        d += 6;
      } else if (src[i] == '\'') {
        strcpy(dest + d, "&#x27;");
        d += 6;
      } else {
        dest[d++] = src[i];
      }
    }
    dest[d] = '\0';
    PUSH(ValStr(dest));
    free(dest);
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "shell") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: shell() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: shell() argument must be a string\n");
      ValFree(&arg);
      return -1;
    }
    const char *src = ValToStrPtr(arg)->data;
    size_t newlen = 0;
    for (int i = 0; src[i] != '\0'; i++) {
      char c = src[i];
      if (c == ';' || c == '&' || c == '|' || c == '$' || c == '`' ||
          c == '>' || c == '<' || c == '\n' || c == '\r' || c == '\'' ||
          c == '"') {
        continue;
      }
      newlen++;
    }
    char *dest = malloc(newlen + 1);
    size_t d = 0;
    for (int i = 0; src[i] != '\0'; i++) {
      char c = src[i];
      if (c == ';' || c == '&' || c == '|' || c == '$' || c == '`' ||
          c == '>' || c == '<' || c == '\n' || c == '\r' || c == '\'' ||
          c == '"') {
        continue;
      }
      dest[d++] = c;
    }
    dest[d] = '\0';
    PUSH(ValStr(dest));
    free(dest);
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "path") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: path() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: path() argument must be a string\n");
      ValFree(&arg);
      return -1;
    }
    const char *src = ValToStrPtr(arg)->data;
    char *temp = strdup(src);
    char *p;
    while ((p = strstr(temp, ".."))) {
      memmove(p, p + 2, strlen(p + 2) + 1);
    }
    char *start = temp;
    while (*start == '/' || *start == '\\') {
      start++;
    }
    if (isalpha((unsigned char)start[0]) && start[1] == ':') {
      start += 2;
      while (*start == '/' || *start == '\\') {
        start++;
      }
    }
    PUSH(ValStr(start));
    free(temp);
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ClipboardSet") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: ClipboardSet() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr,
              "Runtime error: ClipboardSet() argument must be a string\n");
      ValFree(&arg);
      return -1;
    }
    SysClipSetText(ValToStrPtr(arg)->data);
    ValFree(&arg);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ClipboardGet") == 0) {
    char *txt = SysClipGetText();
    PUSH(ValStr(txt));
    free(txt);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "notify") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: notify() expects 2 arguments\n");
      return -1;
    }
    AKSValue msg = POP();
    AKSValue title = POP();
    if (ValKind(title) != VALSTR || ValKind(msg) != VALSTR) {
      fprintf(stderr, "Runtime error: notify() arguments must be strings\n");
      ValFree(&title);
      ValFree(&msg);
      return -1;
    }
    SysNotifyShow(ValToStrPtr(title)->data, ValToStrPtr(msg)->data);
    ValFree(&title);
    ValFree(&msg);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "TrayAdd") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: TrayAdd() expects 2 arguments\n");
      return -1;
    }
    AKSValue tooltip = POP();
    AKSValue icon = POP();
    if (ValKind(icon) != VALSTR || ValKind(tooltip) != VALSTR) {
      fprintf(stderr, "Runtime error: TrayAdd() arguments must be strings\n");
      ValFree(&icon);
      ValFree(&tooltip);
      return -1;
    }
    SysTrayAdd(ValToStrPtr(icon)->data, ValToStrPtr(tooltip)->data);
    ValFree(&icon);
    ValFree(&tooltip);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "TrayRemove") == 0) {
    SysTrayRemove();
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "win") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: win() expects 3 arguments\n");
      return -1;
    }
    AKSValue hval = POP();
    AKSValue wval = POP();
    AKSValue title = POP();
    if (ValKind(title) != VALSTR || ValKind(wval) != VALINT ||
        ValKind(hval) != VALINT) {
      fprintf(stderr, "Runtime error: win() invalid argument types\n");
      ValFree(&title);
      ValFree(&wval);
      ValFree(&hval);
      return -1;
    }
    AKSValue win = SysGUINewWin(ValToStrPtr(title)->data, (int)ValToInt(wval),
                                (int)ValToInt(hval));
    ValFree(&title);
    ValFree(&wval);
    ValFree(&hval);
    PUSH(win);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Button") == 0) {
    if (argc != 6) {
      fprintf(stderr, "Runtime error: Button() expects 6 arguments\n");
      return -1;
    }
    AKSValue hval = POP();
    AKSValue wval = POP();
    AKSValue yval = POP();
    AKSValue xval = POP();
    AKSValue text = POP();
    AKSValue parent = POP();
    if (ValKind(text) != VALSTR || ValKind(parent) != VALINT) {
      fprintf(stderr, "Runtime error: Button() invalid types\n");
      ValFree(&parent);
      ValFree(&text);
      ValFree(&xval);
      ValFree(&yval);
      ValFree(&wval);
      ValFree(&hval);
      return -1;
    }
    AKSValue btn = SysGUINewBtn(parent, ValToStrPtr(text)->data,
                                (int)ValToInt(xval), (int)ValToInt(yval),
                                (int)ValToInt(wval), (int)ValToInt(hval));
    ValFree(&parent);
    ValFree(&text);
    ValFree(&xval);
    ValFree(&yval);
    ValFree(&wval);
    ValFree(&hval);
    PUSH(btn);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MessageBox") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: MessageBox() expects 2 arguments\n");
      return -1;
    }
    AKSValue msg = POP();
    AKSValue title = POP();
    if (ValKind(title) != VALSTR || ValKind(msg) != VALSTR) {
      fprintf(stderr,
              "Runtime error: MessageBox() arguments must be strings\n");
      ValFree(&title);
      ValFree(&msg);
      return -1;
    }
    SysGUIMsgBox(ValToStrPtr(title)->data, ValToStrPtr(msg)->data);
    ValFree(&title);
    ValFree(&msg);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "loop") == 0) {
    int res = SysGUIMsgLoop();
    PUSH(ValInt(res));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SdlInit") == 0) {
    int res = SysSDLInit();
    PUSH(ValBool(res));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SdlWin") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: SdlWin() expects 3 arguments\n");
      return -1;
    }
    AKSValue hval = POP();
    AKSValue wval = POP();
    AKSValue title = POP();
    AKSValue win = SysSDLNewWin(ValToStrPtr(title)->data, (int)ValToInt(wval),
                                (int)ValToInt(hval));
    ValFree(&title);
    ValFree(&wval);
    ValFree(&hval);
    PUSH(win);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SdlClear") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: SdlClear() expects 3 arguments\n");
      return -1;
    }
    AKSValue bval = POP();
    AKSValue gval = POP();
    AKSValue rval = POP();
    SysSDLClear((int)ValToInt(rval), (int)ValToInt(gval), (int)ValToInt(bval));
    ValFree(&rval);
    ValFree(&gval);
    ValFree(&bval);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SdlRect") == 0) {
    if (argc != 7) {
      fprintf(stderr, "Runtime error: SdlRect() expects 7 arguments\n");
      return -1;
    }
    AKSValue bval = POP();
    AKSValue gval = POP();
    AKSValue rval = POP();
    AKSValue hval = POP();
    AKSValue wval = POP();
    AKSValue yval = POP();
    AKSValue xval = POP();
    SysSDLDrawRect((int)ValToInt(xval), (int)ValToInt(yval),
                   (int)ValToInt(wval), (int)ValToInt(hval),
                   (int)ValToInt(rval), (int)ValToInt(gval),
                   (int)ValToInt(bval));
    ValFree(&xval);
    ValFree(&yval);
    ValFree(&wval);
    ValFree(&hval);
    ValFree(&rval);
    ValFree(&gval);
    ValFree(&bval);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SdlCircle") == 0) {
    if (argc != 6) {
      fprintf(stderr, "Runtime error: SdlCircle() expects 6 arguments\n");
      return -1;
    }
    AKSValue bval = POP();
    AKSValue gval = POP();
    AKSValue rval = POP();
    AKSValue radval = POP();
    AKSValue yval = POP();
    AKSValue xval = POP();
    SysSDLDrawCircle((int)ValToInt(xval), (int)ValToInt(yval),
                     (int)ValToInt(radval), (int)ValToInt(rval),
                     (int)ValToInt(gval), (int)ValToInt(bval));
    ValFree(&xval);
    ValFree(&yval);
    ValFree(&radval);
    ValFree(&rval);
    ValFree(&gval);
    ValFree(&bval);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SdlEvent") == 0) {
    int res = SysSDLPollEvent();
    PUSH(ValInt(res));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "GuiDrag") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: GuiDrag() expects 1 argument\n");
      return -1;
    }
    AKSValue win = POP();
    SysGUIEnableDragDrop(win);
    ValFree(&win);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "GuiDrop") == 0) {
    char *files = SysGUIGetDroppedFiles();
    PUSH(ValStr(files));
    free(files);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "DomGet") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: DomGet() expects 1 argument\n");
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: DomGet() argument must be a string\n");
      ValFree(&arg);
      return -1;
    }
    AKSValue el = SysDOMGetElementByID(ValToStrPtr(arg)->data);
    ValFree(&arg);
    PUSH(el);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "DomSet") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: DomSet() expects 2 arguments\n");
      return -1;
    }
    AKSValue html = POP();
    AKSValue el = POP();
    if (ValKind(html) != VALSTR) {
      fprintf(stderr,
              "Runtime error: DomSet() second argument must be a string\n");
      ValFree(&el);
      ValFree(&html);
      return -1;
    }
    SysDOMSetInnerHtml(el, ValToStrPtr(html)->data);
    ValFree(&el);
    ValFree(&html);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "clock") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: clock() expects 0 arguments, got %d\n",
              argc);
      return -1;
    }
    double secs = (double)clock() / CLOCKS_PER_SEC;
    PUSH(ValFloat(secs));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "WriteFile") == 0) {
    AKSValue cap = ValNull();
    if (argc == 3) {
      cap = POP();
    } else if (argc != 2) {
      fprintf(stderr,
              "Runtime error: WriteFile() expects 2 or 3 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue content = POP();
    AKSValue path = POP();
    if (ValKind(path) != VALSTR ||
        (ValKind(content) != VALSTR && ValKind(content) != VALARR)) {
      fprintf(stderr, "Runtime error: WriteFile() arguments must be string or "
                      "byte array\n");
      ValFree(&content);
      ValFree(&path);
      ValFree(&cap);
      return -1;
    }
    if (vm->inrestrictedeval) {
      ValFree(&content);
      ValFree(&path);
      ValFree(&cap);
      return -1;
    }
    if (!(vm->permissions & PERMWRITE)) {
      fprintf(stderr, "Security error: write permission denied\n");
      ValFree(&content);
      ValFree(&path);
      ValFree(&cap);
      return -1;
    }
    if (!IsPathSafe(vm, ValToStrPtr(path)->data)) {
      fprintf(stderr, "Security error: sandbox path traversal blocked\n");
      ValFree(&content);
      ValFree(&path);
      ValFree(&cap);
      return -1;
    }
    if (!ValidateCap(vm, cap, "fs", "write", ValToStrPtr(path)->data)) {
      fprintf(stderr, "Security error: invalid write capability for path\n");
      ValFree(&content);
      ValFree(&path);
      ValFree(&cap);
      return -1;
    }
    ValFree(&cap);

    FILE *f = fopen(ValToStrPtr(path)->data, "wb");
    int success = 0;
    if (f) {
      if (ValKind(content) == VALSTR) {
        fwrite(ValToStrPtr(content)->data, 1, ValToStrPtr(content)->len, f);
      } else if (ValKind(content) == VALARR) {
        AKSArray *a = ValToArr(content);
        for (int i = 0; i < a->count; i++) {
          uint8_t b = (uint8_t)ValToInt(a->items[i]);
          fputc(b, f);
        }
      }
      fclose(f);
      success = 1;
    }
    PUSH(ValBool(success));
    ValFree(&content);
    ValFree(&path);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ReadFileAsync") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: ReadFileAsync() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue pathval = POP();
    if (ValKind(pathval) != VALSTR) {
      fprintf(stderr,
              "Runtime error: ReadFileAsync() argument must be a string\n");
      ValFree(&pathval);
      return -1;
    }
    if (!(vm->permissions & PERMREAD)) {
      fprintf(stderr, "Security error: read permission denied\n");
      ValFree(&pathval);
      return -1;
    }
    if (!IsPathSafe(vm, ValToStrPtr(pathval)->data)) {
      fprintf(stderr, "Security error: sandbox path traversal blocked\n");
      ValFree(&pathval);
      return -1;
    }
    const char *path = ValToStrPtr(pathval)->data;

    VMTask *t = CreateAsyncPendingTask(vm);

#ifdef _WIN32
    HANDLE hFile =
        CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
      t->result = ValNull();
      t->state = 3;
      ValFree(&pathval);
      PUSH(ValTask(t));
      *stacktopptr = stacktop;
      return 1;
    }

    CreateIoCompletionPort(hFile, vm->iocp, (ULONG_PTR)hFile, 0);

    LARGE_INTEGER size;
    GetFileSizeEx(hFile, &size);
    int file_size = (int)size.QuadPart;

    char *buf = malloc(file_size + 1);

    AsyncIOContext *ctx = calloc(1, sizeof(AsyncIOContext));
    ctx->task = t;
    ctx->handle = hFile;
    ctx->buffer = buf;
    ctx->op_type = 0; // read

    BOOL read_res = ReadFile(hFile, buf, file_size, NULL, &ctx->overlapped);
    if (!read_res && GetLastError() != ERROR_IO_PENDING) {
      CloseHandle(hFile);
      free(buf);
      free(ctx);
      t->result = ValNull();
      t->state = 3;
    }
#else
    int fd = AksPosixOpen(path, O_RDONLY, 0);
    if (fd < 0) {
      t->result = ValNull();
      t->state = 3;
      ValFree(&pathval);
      PUSH(ValTask(t));
      *stacktopptr = stacktop;
      return 1;
    }
    struct stat st;
    size_t file_size = 0;
    if (fstat(fd, &st) == 0 && st.st_size > 0) {
      file_size = (size_t)st.st_size;
    }
    char *buf = malloc(file_size + 1);

#ifdef AKS_USE_IO_URING
    AsyncIOContext *ctx = calloc(1, sizeof(AsyncIOContext));
    ctx->task = t;
    ctx->handle = (HANDLE)(uintptr_t)fd;
    ctx->buffer = buf;
    ctx->op_type = 0;

    struct io_uring_sqe *sqe = io_uring_get_sqe(&vm->ring);
    io_uring_prep_read(sqe, fd, buf, file_size, 0);
    io_uring_sqe_set_data(sqe, ctx);
    io_uring_submit(&vm->ring);
#else
    int bytes_read = read(fd, buf, file_size);
    if (bytes_read >= 0) {
      buf[bytes_read] = '\0';
      t->result = ValStrLen(buf, bytes_read);
    } else {
      t->result = ValNull();
    }
    t->state = 3;
    free(buf);
    close(fd);
#endif
#endif

    ValFree(&pathval);
    PUSH(ValTask(t));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "WriteFileAsync") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: WriteFileAsync() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue contentval = POP();
    AKSValue pathval = POP();
    if (ValKind(pathval) != VALSTR || ValKind(contentval) != VALSTR) {
      fprintf(stderr,
              "Runtime error: WriteFileAsync() arguments must be strings\n");
      ValFree(&pathval);
      ValFree(&contentval);
      return -1;
    }
    if (vm->inrestrictedeval) {
      ValFree(&pathval);
      ValFree(&contentval);
      return -1;
    }
    if (!(vm->permissions & PERMWRITE)) {
      fprintf(stderr, "Security error: write permission denied\n");
      ValFree(&pathval);
      ValFree(&contentval);
      return -1;
    }
    if (!IsPathSafe(vm, ValToStrPtr(pathval)->data)) {
      fprintf(stderr, "Security error: sandbox path traversal blocked\n");
      ValFree(&pathval);
      ValFree(&contentval);
      return -1;
    }
    const char *path = ValToStrPtr(pathval)->data;
    const char *content = ValToStrPtr(contentval)->data;
    int len = ValToStrPtr(contentval)->len;

    VMTask *t = CreateAsyncPendingTask(vm);

#ifdef _WIN32
    HANDLE hFile =
        CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
      t->result = ValBool(0);
      t->state = 3;
      ValFree(&pathval);
      ValFree(&contentval);
      PUSH(ValTask(t));
      *stacktopptr = stacktop;
      return 1;
    }

    CreateIoCompletionPort(hFile, vm->iocp, (ULONG_PTR)hFile, 0);

    char *buf = malloc(len + 1);
    memcpy(buf, content, len);
    buf[len] = '\0';

    AsyncIOContext *ctx = calloc(1, sizeof(AsyncIOContext));
    ctx->task = t;
    ctx->handle = hFile;
    ctx->buffer = buf;
    ctx->op_type = 1; // write

    BOOL write_res = WriteFile(hFile, buf, len, NULL, &ctx->overlapped);
    if (!write_res && GetLastError() != ERROR_IO_PENDING) {
      CloseHandle(hFile);
      free(buf);
      free(ctx);
      t->result = ValBool(0);
      t->state = 3;
    }
#else
    int fd = AksPosixOpen(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
      t->result = ValBool(0);
      t->state = 3;
      ValFree(&pathval);
      ValFree(&contentval);
      PUSH(ValTask(t));
      *stacktopptr = stacktop;
      return 1;
    }
    char *buf = malloc(len + 1);
    memcpy(buf, content, len);
    buf[len] = '\0';

#ifdef AKS_USE_IO_URING
    AsyncIOContext *ctx = calloc(1, sizeof(AsyncIOContext));
    ctx->task = t;
    ctx->handle = (HANDLE)(uintptr_t)fd;
    ctx->buffer = buf;
    ctx->op_type = 1;

    struct io_uring_sqe *sqe = io_uring_get_sqe(&vm->ring);
    io_uring_prep_write(sqe, fd, buf, len, 0);
    io_uring_sqe_set_data(sqe, ctx);
    io_uring_submit(&vm->ring);
#else
    int bytes_written = write(fd, buf, len);
    if (bytes_written >= 0) {
      t->result = ValBool(1);
    } else {
      t->result = ValBool(0);
    }
    t->state = 3;
    free(buf);
    close(fd);
#endif
#endif

    ValFree(&pathval);
    ValFree(&contentval);
    PUSH(ValTask(t));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ReadFile") == 0) {
    AKSValue cap = ValNull();
    if (argc == 2) {
      cap = POP();
    } else if (argc != 1) {
      fprintf(stderr,
              "Runtime error: ReadFile() expects 1 or 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue path = POP();
    if (ValKind(path) != VALSTR) {
      fprintf(stderr, "Runtime error: ReadFile() argument must be a string\n");
      ValFree(&path);
      ValFree(&cap);
      return -1;
    }
    if (!(vm->permissions & PERMREAD)) {
      fprintf(stderr, "Security error: read permission denied\n");
      ValFree(&path);
      ValFree(&cap);
      return -1;
    }
    if (!IsPathSafe(vm, ValToStrPtr(path)->data)) {
      fprintf(stderr, "Security error: sandbox path traversal blocked\n");
      ValFree(&path);
      ValFree(&cap);
      return -1;
    }
    if (!ValidateCap(vm, cap, "fs", "read", ValToStrPtr(path)->data)) {
      fprintf(stderr, "Security error: invalid read capability for path\n");
      ValFree(&path);
      ValFree(&cap);
      return -1;
    }
    ValFree(&cap);

    const char *rep_s = NULL;
    if (task && AksTaskReplayStr(task->active_capsule, task->capsule_mode, AKS_EVT_IO, &rep_s)) {
      PUSH(rep_s ? ValStr(rep_s) : ValNull());
    } else {
      FILE *f = fopen(ValToStrPtr(path)->data, "rb");
      if (!f) {
        if (task) AksTaskRecordStr(task->active_capsule, task->capsule_mode, AKS_EVT_IO, "ReadFile", NULL);
        PUSH(ValNull());
      } else {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        rewind(f);
        char *buf = malloc(sz + 1);
        if (buf) {
          size_t rb = fread(buf, 1, sz, f);
          buf[rb] = '\0';
          if (task) AksTaskRecordStr(task->active_capsule, task->capsule_mode, AKS_EVT_IO, "ReadFile", buf);
          PUSH(ValStr(buf));
          free(buf);
        } else {
          if (task) AksTaskRecordStr(task->active_capsule, task->capsule_mode, AKS_EVT_IO, "ReadFile", NULL);
          PUSH(ValNull());
        }
        fclose(f);
      }
    }
    ValFree(&path);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Execute") == 0) {
    AKSValue cap = ValNull();
    if (argc == 2) {
      cap = POP();
    } else if (argc != 1) {
      fprintf(stderr,
              "Runtime error: Execute() expects 1 or 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue cmd = POP();
    if (ValKind(cmd) != VALSTR) {
      fprintf(stderr, "Runtime error: Execute() argument must be a string\n");
      ValFree(&cmd);
      ValFree(&cap);
      return -1;
    }
    if (vm->sandboxenabled) {
      fprintf(stderr,
              "Security error: command execution disabled in sandbox mode\n");
      ValFree(&cmd);
      ValFree(&cap);
      return -1;
    }
    if (vm->inrestrictedeval) {
      fprintf(stderr,
              "Security error: exec() disabled in restricted eval mode\n");
      ValFree(&cmd);
      ValFree(&cap);
      return -1;
    }
    if (!(vm->permissions & PERMEXEC)) {
      fprintf(stderr, "Security error: execution permission denied\n");
      ValFree(&cmd);
      ValFree(&cap);
      return -1;
    }
    if (!ValidateCap(vm, cap, "exec", "execute", NULL)) {
      fprintf(stderr, "Security error: invalid execution capability\n");
      ValFree(&cmd);
      ValFree(&cap);
      return -1;
    }
    ValFree(&cap);
#ifdef _WIN32
    FILE *f = _popen(ValToStrPtr(cmd)->data, "r");
#else
    FILE *f = popen(ValToStrPtr(cmd)->data, "r");
#endif
    if (!f) {
      PUSH(ValNull());
    } else {
      size_t cap = 256;
      size_t count = 0;
      char *buf = malloc(cap);
      char chunk[256];
      while (fgets(chunk, sizeof(chunk), f)) {
        size_t len = strlen(chunk);
        if (count + len >= cap) {
          cap = cap * 2 + len;
          buf = realloc(buf, cap);
        }
        memcpy(buf + count, chunk, len);
        count += len;
      }
      buf[count] = '\0';
#ifdef _WIN32
      _pclose(f);
#else
      pclose(f);
#endif
      PUSH(ValStr(buf));
      free(buf);
    }
    ValFree(&cmd);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "exit") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: exit() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    int code = (int)ValToInt(arg);
    ValFree(&arg);
    exit(code);
    return 1;
  }
  if (strcmp(name, "FileOpen") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: FileOpen() expects 2 arguments (path, mode)\n");
      return -1;
    }
    AKSValue modeval = POP();
    AKSValue pathval = POP();
    int slot = -1;
    if (ValKind(pathval) == VALSTR && ValToStrPtr(pathval) &&
        ValKind(modeval) == VALSTR && ValToStrPtr(modeval)) {
      slot =
          AksFileOpen(ValToStrPtr(pathval)->data, ValToStrPtr(modeval)->data);
    }
    ValFree(&modeval);
    ValFree(&pathval);
    PUSH(ValInt(slot));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileClose") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: FileClose() expects 1 argument (id)\n");
      return -1;
    }
    AKSValue idval = POP();
    int ok = 0;
    if (ValKind(idval) == VALINT) {
      ok = AksFileClose((int)ValToInt(idval));
    }
    ValFree(&idval);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileReadLine") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: FileReadLine() expects 1 argument (id)\n");
      return -1;
    }
    AKSValue idval = POP();
    AKSValue res = ValNull();
    if (ValKind(idval) == VALINT) {
      char *line = AksFileReadLine((int)ValToInt(idval));
      if (line) {
        res = ValStr(line);
        free(line);
      }
    }
    ValFree(&idval);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileReadBytes") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: FileReadBytes() expects 2 arguments (id, count)\n");
      return -1;
    }
    AKSValue countval = POP();
    AKSValue idval = POP();
    AKSValue res = ValNull();
    if (ValKind(idval) == VALINT && ValKind(countval) == VALINT) {
      size_t count = (size_t)ValToInt(countval);
      size_t out_len = 0;
      char *data = AksFileReadBytes((int)ValToInt(idval), count, &out_len);
      if (data) {
        res = ValStrLen(data, (int)out_len);
        free(data);
      }
    }
    ValFree(&countval);
    ValFree(&idval);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileWrite") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: FileWrite() expects 2 arguments (id, str)\n");
      return -1;
    }
    AKSValue strval = POP();
    AKSValue idval = POP();
    int ok = 0;
    if (ValKind(idval) == VALINT && ValKind(strval) == VALSTR &&
        ValToStrPtr(strval)) {
      AKSString *s = ValToStrPtr(strval);
      ok = AksFileWrite((int)ValToInt(idval), s->data, s->len);
    }
    ValFree(&strval);
    ValFree(&idval);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileWriteLine") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: FileWriteLine() expects 2 arguments (id, str)\n");
      return -1;
    }
    AKSValue strval = POP();
    AKSValue idval = POP();
    int ok = 0;
    if (ValKind(idval) == VALINT && ValKind(strval) == VALSTR &&
        ValToStrPtr(strval)) {
      AKSString *s = ValToStrPtr(strval);
      ok = AksFileWriteLine((int)ValToInt(idval), s->data, s->len);
    }
    ValFree(&strval);
    ValFree(&idval);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileSeek") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: FileSeek() expects 3 arguments (id, "
                      "offset, whence)\n");
      return -1;
    }
    AKSValue whenceval = POP();
    AKSValue offsetval = POP();
    AKSValue idval = POP();
    int ok = 0;
    if (ValKind(idval) == VALINT && ValKind(offsetval) == VALINT &&
        ValKind(whenceval) == VALINT) {
      ok = AksFileSeek((int)ValToInt(idval), (long)ValToInt(offsetval),
                       (int)ValToInt(whenceval));
    }
    ValFree(&whenceval);
    ValFree(&offsetval);
    ValFree(&idval);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileTell") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: FileTell() expects 1 argument (id)\n");
      return -1;
    }
    AKSValue idval = POP();
    long pos = -1;
    if (ValKind(idval) == VALINT) {
      pos = AksFileTell((int)ValToInt(idval));
    }
    ValFree(&idval);
    PUSH(ValInt((int64_t)pos));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileFlush") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: FileFlush() expects 1 argument (id)\n");
      return -1;
    }
    AKSValue idval = POP();
    int ok = 0;
    if (ValKind(idval) == VALINT) {
      ok = AksFileFlush((int)ValToInt(idval));
    }
    ValFree(&idval);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileEof") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: FileEof() expects 1 argument (id)\n");
      return -1;
    }
    AKSValue idval = POP();
    int is_eof = 1;
    if (ValKind(idval) == VALINT) {
      is_eof = AksFileEof((int)ValToInt(idval));
    }
    ValFree(&idval);
    PUSH(ValBool(is_eof));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileSystemExists") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: FileSystemExists() expects 1 argument (path)\n");
      return -1;
    }
    AKSValue pval = POP();
    int exists = 0;
    if (ValKind(pval) == VALSTR && ValToStrPtr(pval)) {
#ifdef _WIN32
      DWORD attr = GetFileAttributesA(ValToStrPtr(pval)->data);
      exists = (attr != INVALID_FILE_ATTRIBUTES);
#else
      exists = (access(ValToStrPtr(pval)->data, 0) == 0);
#endif
    }
    ValFree(&pval);
    PUSH(ValBool(exists));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileSystemListDir") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: FileSystemListDir() expects 1 argument (path)\n");
      return -1;
    }
    AKSValue pval = POP();
    AKSValue arrval = ValArr(4);
    if (ValKind(pval) == VALSTR && ValToStrPtr(pval)) {
#ifdef _WIN32
      const char *dir = ValToStrPtr(pval)->data;
      char pattern[MAX_PATH];
      snprintf(pattern, sizeof(pattern), "%s\\*", dir);
      WIN32_FIND_DATAA fd;
      HANDLE hFind = FindFirstFileA(pattern, &fd);
      if (hFind != INVALID_HANDLE_VALUE) {
        do {
          if (strcmp(fd.cFileName, ".") != 0 &&
              strcmp(fd.cFileName, "..") != 0) {
            AKSValue item = ValStr(fd.cFileName);
            AKSArray *a = ValToArr(arrval);
            if (a->count >= a->capacity) {
              a->capacity = a->capacity == 0 ? 4 : a->capacity * 2;
              a->items =
                  (AKSValue *)realloc(a->items, a->capacity * sizeof(AKSValue));
            }
            a->items[a->count++] = item;
          }
        } while (FindNextFileA(hFind, &fd));
        FindClose(hFind);
      }
#endif
    }
    ValFree(&pval);
    PUSH(arrval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileSystemMakeDir") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: FileSystemMakeDir() expects 1 argument (path)\n");
      return -1;
    }
    AKSValue pval = POP();
    int ok = 0;
    if (ValKind(pval) == VALSTR && ValToStrPtr(pval)) {
#ifdef _WIN32
      ok = CreateDirectoryA(ValToStrPtr(pval)->data, NULL) != 0;
#endif
    }
    ValFree(&pval);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  return 0;
#undef PUSH
#undef POP
}
