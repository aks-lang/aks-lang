// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "vm_stdlib.h"

int ExecuteStdlibDb(VM *vm, VMTask *task, const char *name, int argc,
                    AKSValue **stacktopptr) {
  AKSValue *stacktop = *stacktopptr;
  AKSValue *stacklimit = task->stack + (task->stackcap > 0 ? task->stackcap : MAXSTACK);
#define PUSH(val) AKS_STDLIB_PUSH(val)
#define POP() AKS_STDLIB_POP()

  if (strcmp(name, "SimdCrc32cC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: SimdCrc32cC() expects 1 arg\n");
      return -1;
    }
    AKSValue SV = POP();
    if (ValKind(SV) != VALSTR) {
      ValFree(&SV);
      PUSH(ValInt(0));
      *stacktopptr = stacktop;
      return 1;
    }
    const uint8_t *sc_d = (const uint8_t *)ValToStrPtr(SV)->data;
    int sc_len = ValToStrPtr(SV)->len;
    uint32_t sc_crc = 0xFFFFFFFFu;
    int sc_i = 0;
#if defined(__SSE4_2__) || defined(_M_X64) || defined(_M_IX86)
    while (sc_i + 8 <= sc_len) {
      uint64_t sc_v;
      memcpy(&sc_v, sc_d + sc_i, 8);
      sc_crc = (uint32_t)_mm_crc32_u64(sc_crc, sc_v);
      sc_i += 8;
    }
    while (sc_i + 4 <= sc_len) {
      sc_crc = _mm_crc32_u32(sc_crc, *(const uint32_t *)(sc_d + sc_i));
      sc_i += 4;
    }
    while (sc_i < sc_len) {
      sc_crc = _mm_crc32_u8(sc_crc, sc_d[sc_i++]);
    }
#else
    (void)sc_i;
    sc_crc = AksCrc32cSw(sc_crc, sc_d, (size_t)(sc_len > 0 ? sc_len : 0));
#endif
    sc_crc ^= 0xFFFFFFFFu;
    ValFree(&SV);
    PUSH(ValInt((int64_t)sc_crc));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ZipArchiveCreateC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: ZipArchiveCreateC() expects 2 args "
                      "(zip_path, files_array)\n");
      return -1;
    }
    AKSValue fv = POP(), pv = POP();
    const char *zpath =
        (ValKind(pv) == VALSTR) ? ValToStrPtr(pv)->data : "output.zip";
    AKSArray *farr = ValToArr(fv);
    FILE *zf = fopen(zpath, "wb");
    int ok = 0;
    if (zf && farr) {
      typedef struct {
        char name[256];
        uint32_t offset;
        uint32_t crc;
        uint32_t size;
      } ZipEntryInfo;
      ZipEntryInfo *entries = calloc(farr->count + 1, sizeof(ZipEntryInfo));
      uint32_t cd_offset = 0;
      for (int i = 0; i < farr->count; i++) {
        const char *item_name = "";
        const char *item_data = "";
        size_t item_len = 0;
        char *allocated_data = NULL;
        if (ValKind(farr->items[i]) == VALSTR) {
          item_name = ValToStrPtr(farr->items[i])->data;
          FILE *inf = fopen(item_name, "rb");
          if (inf) {
            fseek(inf, 0, SEEK_END);
            item_len = ftell(inf);
            fseek(inf, 0, SEEK_SET);
            allocated_data = malloc(item_len + 1);
            if (allocated_data) {
              size_t rd = fread(allocated_data, 1, item_len, inf);
              allocated_data[rd] = '\0';
              item_len = (long)rd;
              item_data = allocated_data;
            }
            fclose(inf);
          }
        } else if (ValKind(farr->items[i]) == VALSTRUCT) {
          AKSStruct *st = ValToObj(farr->items[i]);
          for (int f = 0; f < st->fieldcount; f++) {
            if (strcmp(st->fieldnames[f], "name") == 0 &&
                ValKind(st->fieldvals[f]) == VALSTR)
              item_name = ValToStrPtr(st->fieldvals[f])->data;
            if (strcmp(st->fieldnames[f], "data") == 0 &&
                ValKind(st->fieldvals[f]) == VALSTR) {
              item_data = ValToStrPtr(st->fieldvals[f])->data;
              item_len = (size_t)ValToStrPtr(st->fieldvals[f])->len;
            }
          }
        }
        strncpy(entries[i].name, item_name, 255);
        entries[i].offset = (uint32_t)ftell(zf);
        entries[i].size = (uint32_t)item_len;
        uint32_t crc = 0xFFFFFFFF;
        for (size_t b = 0; b < item_len; b++) {
          crc ^= (uint8_t)item_data[b];
          for (int k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320 & (-(int)(crc & 1)));
        }
        entries[i].crc = ~crc;

        uint16_t nlen = (uint16_t)strlen(item_name);
        uint8_t lfh[30] = {0x50, 0x4B, 0x03, 0x04, 20, 0, 0, 0, 0, 0,
                           0,    0,    0,    0,    0,  0, 0, 0, 0, 0,
                           0,    0,    0,    0,    0,  0, 0, 0, 0, 0};
        memcpy(lfh + 14, &entries[i].crc, 4);
        memcpy(lfh + 18, &entries[i].size, 4);
        memcpy(lfh + 22, &entries[i].size, 4);
        memcpy(lfh + 26, &nlen, 2);
        fwrite(lfh, 1, 30, zf);
        fwrite(item_name, 1, nlen, zf);
        if (item_len > 0) {
          fwrite(item_data, 1, item_len, zf);
        }
        if (allocated_data)
          free(allocated_data);
      }

      cd_offset = (uint32_t)ftell(zf);
      for (int i = 0; i < farr->count; i++) {
        uint16_t nlen = (uint16_t)strlen(entries[i].name);
        uint8_t cdh[46] = {0x50, 0x4B, 0x01, 0x02, 20, 0, 20, 0, 0, 0, 0, 0,
                           0,    0,    0,    0,    0,  0, 0,  0, 0, 0, 0, 0,
                           0,    0,    0,    0,    0,  0, 0,  0, 0, 0, 0, 0,
                           0,    0,    0,    0,    0,  0, 0,  0, 0, 0};
        memcpy(cdh + 16, &entries[i].crc, 4);
        memcpy(cdh + 20, &entries[i].size, 4);
        memcpy(cdh + 24, &entries[i].size, 4);
        memcpy(cdh + 28, &nlen, 2);
        memcpy(cdh + 42, &entries[i].offset, 4);
        fwrite(cdh, 1, 46, zf);
        fwrite(entries[i].name, 1, nlen, zf);
      }
      uint32_t cd_size = (uint32_t)ftell(zf) - cd_offset;
      uint16_t total_ent = (uint16_t)farr->count;
      uint8_t eocd[22] = {0x50, 0x4B, 0x05, 0x06, 0, 0, 0, 0, 0, 0, 0,
                          0,    0,    0,    0,    0, 0, 0, 0, 0, 0, 0};
      memcpy(eocd + 8, &total_ent, 2);
      memcpy(eocd + 10, &total_ent, 2);
      memcpy(eocd + 12, &cd_size, 4);
      memcpy(eocd + 16, &cd_offset, 4);
      fwrite(eocd, 1, 22, zf);
      fclose(zf);
      free(entries);
      ok = 1;
    }
    ValFree(&fv);
    ValFree(&pv);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ZipArchiveListC") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: ZipArchiveListC() expects 1 arg (zip_path)\n");
      return -1;
    }
    AKSValue pv = POP();
    const char *zpath = (ValKind(pv) == VALSTR) ? ValToStrPtr(pv)->data : "";
    FILE *zf = fopen(zpath, "rb");
    AKSValue res = ValArr(8);
    AKSArray *ra = ValToArr(res);
    if (zf) {
      uint8_t sig[4];
      while (fread(sig, 1, 4, zf) == 4) {
        if (sig[0] == 0x50 && sig[1] == 0x4B && sig[2] == 0x03 &&
            sig[3] == 0x04) {
          uint8_t hdr[26];
          if (fread(hdr, 1, 26, zf) != 26)
            break;
          uint16_t nlen = *(uint16_t *)(hdr + 22);
          uint16_t elen = *(uint16_t *)(hdr + 24);
          uint32_t csize = *(uint32_t *)(hdr + 14);
          char *ename = malloc(nlen + 1);
          if (ename) {
            size_t rd = fread(ename, 1, nlen, zf);
            ename[rd] = '\0';
            AksArrPush(ra, ValStr(ename));
            free(ename);
          }
          if (elen > 0)
            fseek(zf, elen, SEEK_CUR);
          if (csize > 0)
            fseek(zf, csize, SEEK_CUR);
        } else {
          break;
        }
      }
      fclose(zf);
    }
    ValFree(&pv);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ZipArchiveExtractC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: ZipArchiveExtractC() expects 2 args "
                      "(zip_path, dest_dir)\n");
      return -1;
    }
    AKSValue dv = POP(), pv = POP();
    const char *zpath = (ValKind(pv) == VALSTR) ? ValToStrPtr(pv)->data : "";
    const char *dest = (ValKind(dv) == VALSTR) ? ValToStrPtr(dv)->data : ".";
#ifdef _WIN32
    CreateDirectoryA(dest, NULL);
#else
    mkdir(dest, 0755);
#endif
    FILE *zf = fopen(zpath, "rb");
    int extracted = 0;
    if (zf) {
      uint8_t sig[4];
      while (fread(sig, 1, 4, zf) == 4) {
        if (sig[0] == 0x50 && sig[1] == 0x4B && sig[2] == 0x03 &&
            sig[3] == 0x04) {
          uint8_t hdr[26];
          if (fread(hdr, 1, 26, zf) != 26)
            break;
          uint16_t nlen = *(uint16_t *)(hdr + 22);
          uint16_t elen = *(uint16_t *)(hdr + 24);
          uint32_t csize = *(uint32_t *)(hdr + 14);
          char *ename = malloc(nlen + 1);
          if (ename) {
            size_t rd_name = fread(ename, 1, nlen, zf);
            ename[rd_name] = '\0';
            if (elen > 0)
              fseek(zf, elen, SEEK_CUR);
            char outpath[MAX_PATH];
            snprintf(outpath, sizeof(outpath), "%s/%s", dest, ename);
            FILE *outf = fopen(outpath, "wb");
            if (outf) {
              if (csize > 0) {
                uint8_t *dbuf = malloc(csize);
                if (dbuf) {
                  size_t rd_data = fread(dbuf, 1, csize, zf);
                  if (rd_data > 0)
                    fwrite(dbuf, 1, rd_data, outf);
                  free(dbuf);
                }
              }
              fclose(outf);
              extracted++;
            } else {
              if (csize > 0)
                fseek(zf, csize, SEEK_CUR);
            }
            free(ename);
          }
        } else {
          break;
        }
      }
      fclose(zf);
    }
    ValFree(&dv);
    ValFree(&pv);
    PUSH(ValInt(extracted));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HuffmanDecode") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: HuffmanDecode() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue strval = POP();
    if (ValKind(strval) != VALSTR) {
      fprintf(stderr,
              "Runtime error: HuffmanDecode() argument must be a string\n");
      ValFree(&strval);
      return -1;
    }
    const char *data = ValToStrPtr(strval)->data;
    int len = ValToStrPtr(strval)->len;
    int dec_len = 0;
    char *dec_bytes = HuffmanDecodeStr(data, len, &dec_len);
    if (!dec_bytes) {
      PUSH(ValStr(""));
    } else {
      AKSValue res = ValStrLen(dec_bytes, dec_len);
      PUSH(res);
      free(dec_bytes);
    }
    ValFree(&strval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SecureString") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: SecureString() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr,
              "Runtime error: SecureString() argument must be a string\n");
      ValFree(&arg);
      return -1;
    }
    AKSValue ss = ValStruct("SecureString");
    ValToObj(ss)->fieldcount = 1;
    ValToObj(ss)->fieldnames = malloc(sizeof(char *));
    ValToObj(ss)->fieldvals = malloc(sizeof(AKSValue));
    ValToObj(ss)->fieldnames[0] = strdup("data");
    ValToObj(ss)->fieldvals[0] = arg;
    PUSH(ss);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CryptCompare") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: CryptCompare() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue b = POP();
    AKSValue a = POP();
    if (ValKind(a) != VALSTR || ValKind(b) != VALSTR) {
      fprintf(stderr,
              "Runtime error: CryptCompare() arguments must be strings\n");
      ValFree(&a);
      ValFree(&b);
      return -1;
    }
    int alen = ValToStrPtr(a)->len;
    int blen = ValToStrPtr(b)->len;
    int result = 0;
    if (alen != blen) {
      result = 1;
    }
    int len = alen < blen ? alen : blen;
    for (int i = 0; i < len; i++) {
      result |= ValToStrPtr(a)->data[i] ^ ValToStrPtr(b)->data[i];
    }
    PUSH(ValBool(result == 0 && alen == blen));
    ValFree(&a);
    ValFree(&b);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ConstantTimeCompare") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: ConstantTimeCompare() expects 2 arguments, got %d\n",
          argc);
      return -1;
    }
    AKSValue b = POP();
    AKSValue a = POP();
    if (ValKind(a) != VALSTR || ValKind(b) != VALSTR) {
      fprintf(
          stderr,
          "Runtime error: ConstantTimeCompare() arguments must be strings\n");
      ValFree(&a);
      ValFree(&b);
      return -1;
    }
    int alen = ValToStrPtr(a)->len;
    int blen = ValToStrPtr(b)->len;
    int result = 0;
    if (alen != blen) {
      result = 1;
    }
    int len = alen < blen ? alen : blen;
    for (int i = 0; i < len; i++) {
      result |= ValToStrPtr(a)->data[i] ^ ValToStrPtr(b)->data[i];
    }
    PUSH(ValBool(result == 0 && alen == blen));
    ValFree(&a);
    ValFree(&b);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MD5") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: MD5() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: MD5() argument must be a string\n");
      ValFree(&arg);
      return -1;
    }
    AKSMD5CTX ctx;
    uint8_t digest[16];
    MD5Init(&ctx);
    MD5Update(&ctx, (const uint8_t *)ValToStrPtr(arg)->data,
              ValToStrPtr(arg)->len);
    MD5Final(&ctx, digest);

    char hashstr[33];
    for (int i = 0; i < 16; i++) {
      sprintf(&hashstr[i * 2], "%02x", digest[i]);
    }
    hashstr[32] = '\0';
    PUSH(ValStr(hashstr));
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SHA256") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: SHA256() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: SHA256() argument must be a string\n");
      ValFree(&arg);
      return -1;
    }
    AKSSHA256CTX ctx;
    uint8_t digest[32];
    Sha256Init(&ctx);
    Sha256Update(&ctx, (const uint8_t *)ValToStrPtr(arg)->data,
                 ValToStrPtr(arg)->len);
    Sha256Final(&ctx, digest);

    char hashstr[65];
    for (int i = 0; i < 32; i++) {
      sprintf(&hashstr[i * 2], "%02x", digest[i]);
    }
    hashstr[64] = '\0';
    PUSH(ValStr(hashstr));
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SHA512") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: SHA512() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: SHA512() argument must be a string\n");
      ValFree(&arg);
      return -1;
    }
    uint8_t digest[64];
    CryptoSha512((const uint8_t *)ValToStrPtr(arg)->data, ValToStrPtr(arg)->len,
                 digest);
    char hashstr[129];
    HexEncodeC(digest, 64, hashstr);
    PUSH(ValStr(hashstr));
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SHA3256") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: SHA3256() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: SHA3256() argument must be a string\n");
      ValFree(&arg);
      return -1;
    }
    uint8_t digest[32];
    KeccakHash((const uint8_t *)ValToStrPtr(arg)->data, ValToStrPtr(arg)->len,
               digest, 32, 136);
    char hashstr[65];
    HexEncodeC(digest, 32, hashstr);
    PUSH(ValStr(hashstr));
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SHA3512") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: SHA3512() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: SHA3512() argument must be a string\n");
      ValFree(&arg);
      return -1;
    }
    uint8_t digest[64];
    KeccakHash((const uint8_t *)ValToStrPtr(arg)->data, ValToStrPtr(arg)->len,
               digest, 64, 72);
    char hashstr[129];
    HexEncodeC(digest, 64, hashstr);
    PUSH(ValStr(hashstr));
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "AES256GCMEncrypt") == 0) {
    if (argc != 4) {
      fprintf(stderr,
              "Runtime error: AES256GCMEncrypt() expects 4 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue aad = POP();
    AKSValue pt = POP();
    AKSValue iv = POP();
    AKSValue key = POP();
    if (ValKind(key) != VALSTR || ValKind(iv) != VALSTR ||
        ValKind(pt) != VALSTR || ValKind(aad) != VALSTR) {
      fprintf(stderr,
              "Runtime error: AES256GCMEncrypt() invalid argument types\n");
      ValFree(&aad);
      ValFree(&pt);
      ValFree(&iv);
      ValFree(&key);
      return -1;
    }
    uint8_t key_b[32], iv_b[12];
    HexDecodeC(ValToStrPtr(key)->data, key_b);
    HexDecodeC(ValToStrPtr(iv)->data, iv_b);
    size_t pt_len = ValToStrPtr(pt)->len;
    uint8_t *ct = malloc(pt_len > 0 ? pt_len : 1);
    uint8_t tag[16];
    int res = AesGcmEncrypt(
        key_b, 32, iv_b, 12, (const uint8_t *)ValToStrPtr(aad)->data,
        ValToStrPtr(aad)->len, (const uint8_t *)ValToStrPtr(pt)->data, pt_len,
        ct, tag, 16);
    if (res) {
      char *ct_hex = malloc(pt_len * 2 + 1);
      HexEncodeC(ct, pt_len, ct_hex);
      char tag_hex[33];
      HexEncodeC(tag, 16, tag_hex);
      AKSValue struct_val = ValStruct("AesGcmResult");
      AKSStruct *s = ValToObj(struct_val);
      s->fieldcount = 2;
      s->fieldnames = malloc(2 * sizeof(char *));
      s->fieldnames[0] = strdup("ciphertext");
      s->fieldnames[1] = strdup("tag");
      s->fieldvals = malloc(2 * sizeof(AKSValue));
      s->fieldvals[0] = ValStr(ct_hex);
      s->fieldvals[1] = ValStr(tag_hex);
      PUSH(struct_val);
      free(ct_hex);
    } else {
      PUSH(ValNull());
    }
    free(ct);
    ValFree(&aad);
    ValFree(&pt);
    ValFree(&iv);
    ValFree(&key);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "AES256GCMDecrypt") == 0) {
    if (argc != 5) {
      fprintf(stderr,
              "Runtime error: AES256GCMDecrypt() expects 5 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue aad = POP();
    AKSValue tag = POP();
    AKSValue ct = POP();
    AKSValue iv = POP();
    AKSValue key = POP();
    if (ValKind(key) != VALSTR || ValKind(iv) != VALSTR ||
        ValKind(ct) != VALSTR || ValKind(tag) != VALSTR ||
        ValKind(aad) != VALSTR) {
      fprintf(stderr,
              "Runtime error: AES256GCMDecrypt() invalid argument types\n");
      ValFree(&aad);
      ValFree(&tag);
      ValFree(&ct);
      ValFree(&iv);
      ValFree(&key);
      return -1;
    }
    uint8_t key_b[32], iv_b[12], tag_b[16];
    HexDecodeC(ValToStrPtr(key)->data, key_b);
    HexDecodeC(ValToStrPtr(iv)->data, iv_b);
    HexDecodeC(ValToStrPtr(tag)->data, tag_b);
    size_t ct_len = strlen(ValToStrPtr(ct)->data) / 2;
    uint8_t *ct_b = malloc(ct_len > 0 ? ct_len : 1);
    HexDecodeC(ValToStrPtr(ct)->data, ct_b);
    uint8_t *pt = malloc(ct_len + 1);
    int res = AesGcmDecrypt(key_b, 32, iv_b, 12,
                            (const uint8_t *)ValToStrPtr(aad)->data,
                            ValToStrPtr(aad)->len, ct_b, ct_len, tag_b, 16, pt);
    if (res) {
      pt[ct_len] = '\0';
      PUSH(ValStr((char *)pt));
    } else {
      PUSH(ValNull());
    }
    free(ct_b);
    free(pt);
    ValFree(&aad);
    ValFree(&tag);
    ValFree(&ct);
    ValFree(&iv);
    ValFree(&key);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Chacha20Poly1305Encrypt") == 0) {
    if (argc != 4) {
      fprintf(stderr,
              "Runtime error: Chacha20Poly1305Encrypt() expects 4 arguments, "
              "got %d\n",
              argc);
      return -1;
    }
    AKSValue aad = POP();
    AKSValue pt = POP();
    AKSValue iv = POP();
    AKSValue key = POP();
    if (ValKind(key) != VALSTR || ValKind(iv) != VALSTR ||
        ValKind(pt) != VALSTR || ValKind(aad) != VALSTR) {
      fprintf(
          stderr,
          "Runtime error: Chacha20Poly1305Encrypt() invalid argument types\n");
      ValFree(&aad);
      ValFree(&pt);
      ValFree(&iv);
      ValFree(&key);
      return -1;
    }
    uint8_t key_b[32], iv_b[12];
    HexDecodeC(ValToStrPtr(key)->data, key_b);
    HexDecodeC(ValToStrPtr(iv)->data, iv_b);
    size_t pt_len = ValToStrPtr(pt)->len;
    uint8_t *ct = malloc(pt_len > 0 ? pt_len : 1);
    uint8_t tag[16];
    int res = Chacha20Poly1305EncryptC(
        key_b, 32, iv_b, 12, (const uint8_t *)ValToStrPtr(aad)->data,
        ValToStrPtr(aad)->len, (const uint8_t *)ValToStrPtr(pt)->data, pt_len,
        ct, tag, 16);
    if (res) {
      char *ct_hex = malloc(pt_len * 2 + 1);
      HexEncodeC(ct, pt_len, ct_hex);
      char tag_hex[33];
      HexEncodeC(tag, 16, tag_hex);
      AKSValue struct_val = ValStruct("ChaChaPolyResult");
      AKSStruct *s = ValToObj(struct_val);
      s->fieldcount = 2;
      s->fieldnames = malloc(2 * sizeof(char *));
      s->fieldnames[0] = strdup("ciphertext");
      s->fieldnames[1] = strdup("tag");
      s->fieldvals = malloc(2 * sizeof(AKSValue));
      s->fieldvals[0] = ValStr(ct_hex);
      s->fieldvals[1] = ValStr(tag_hex);
      PUSH(struct_val);
      free(ct_hex);
    } else {
      PUSH(ValNull());
    }
    free(ct);
    ValFree(&aad);
    ValFree(&pt);
    ValFree(&iv);
    ValFree(&key);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Chacha20Poly1305Decrypt") == 0) {
    if (argc != 5) {
      fprintf(stderr,
              "Runtime error: Chacha20Poly1305Decrypt() expects 5 arguments, "
              "got %d\n",
              argc);
      return -1;
    }
    AKSValue aad = POP();
    AKSValue tag = POP();
    AKSValue ct = POP();
    AKSValue iv = POP();
    AKSValue key = POP();
    if (ValKind(key) != VALSTR || ValKind(iv) != VALSTR ||
        ValKind(ct) != VALSTR || ValKind(tag) != VALSTR ||
        ValKind(aad) != VALSTR) {
      fprintf(
          stderr,
          "Runtime error: Chacha20Poly1305Decrypt() invalid argument types\n");
      ValFree(&aad);
      ValFree(&tag);
      ValFree(&ct);
      ValFree(&iv);
      ValFree(&key);
      return -1;
    }
    uint8_t key_b[32], iv_b[12], tag_b[16];
    HexDecodeC(ValToStrPtr(key)->data, key_b);
    HexDecodeC(ValToStrPtr(iv)->data, iv_b);
    HexDecodeC(ValToStrPtr(tag)->data, tag_b);
    size_t ct_len = strlen(ValToStrPtr(ct)->data) / 2;
    uint8_t *ct_b = malloc(ct_len > 0 ? ct_len : 1);
    HexDecodeC(ValToStrPtr(ct)->data, ct_b);
    uint8_t *pt = malloc(ct_len + 1);
    int res = Chacha20Poly1305DecryptC(
        key_b, 32, iv_b, 12, (const uint8_t *)ValToStrPtr(aad)->data,
        ValToStrPtr(aad)->len, ct_b, ct_len, tag_b, 16, pt);
    if (res) {
      pt[ct_len] = '\0';
      PUSH(ValStr((char *)pt));
    } else {
      PUSH(ValNull());
    }
    free(ct_b);
    free(pt);
    ValFree(&aad);
    ValFree(&tag);
    ValFree(&ct);
    ValFree(&iv);
    ValFree(&key);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HMACSHA256") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: HMACSHA256() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue data = POP();
    AKSValue key = POP();
    if (ValKind(key) != VALSTR || ValKind(data) != VALSTR) {
      fprintf(stderr, "Runtime error: HMACSHA256() invalid argument types\n");
      ValFree(&data);
      ValFree(&key);
      return -1;
    }
    uint8_t digest[32];
    CryptoHMAC(BCRYPT_SHA256_ALGORITHM, (const uint8_t *)ValToStrPtr(key)->data,
               ValToStrPtr(key)->len, (const uint8_t *)ValToStrPtr(data)->data,
               ValToStrPtr(data)->len, digest, 32);
    char hashstr[65];
    HexEncodeC(digest, 32, hashstr);
    PUSH(ValStr(hashstr));
    ValFree(&data);
    ValFree(&key);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HMACSHA512") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: HMACSHA512() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue data = POP();
    AKSValue key = POP();
    if (ValKind(key) != VALSTR || ValKind(data) != VALSTR) {
      fprintf(stderr, "Runtime error: HMACSHA512() invalid argument types\n");
      ValFree(&data);
      ValFree(&key);
      return -1;
    }
    uint8_t digest[64];
    CryptoHMAC(BCRYPT_SHA512_ALGORITHM, (const uint8_t *)ValToStrPtr(key)->data,
               ValToStrPtr(key)->len, (const uint8_t *)ValToStrPtr(data)->data,
               ValToStrPtr(data)->len, digest, 64);
    char hashstr[129];
    HexEncodeC(digest, 64, hashstr);
    PUSH(ValStr(hashstr));
    ValFree(&data);
    ValFree(&key);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "PBKDF2") == 0) {
    if (argc != 4) {
      fprintf(stderr, "Runtime error: PBKDF2() expects 4 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue key_len_val = POP();
    AKSValue iter_val = POP();
    AKSValue salt = POP();
    AKSValue pwd = POP();
    if (ValKind(pwd) != VALSTR || ValKind(salt) != VALSTR ||
        ValKind(iter_val) != VALINT || ValKind(key_len_val) != VALINT) {
      fprintf(stderr, "Runtime error: PBKDF2() invalid argument types\n");
      ValFree(&key_len_val);
      ValFree(&iter_val);
      ValFree(&salt);
      ValFree(&pwd);
      return -1;
    }
    int iterations = (int)ValToInt(iter_val);
    int key_len = (int)ValToInt(key_len_val);
    uint8_t *dk = (uint8_t *)malloc(key_len > 0 ? (size_t)key_len : 1);
    int ok =
        (key_len > 0 && iterations > 0 && dk)
            ? CryptoPbkdf2Sha256C((const uint8_t *)ValToStrPtr(pwd)->data,
                                  (size_t)ValToStrPtr(pwd)->len,
                                  (const uint8_t *)ValToStrPtr(salt)->data,
                                  (size_t)ValToStrPtr(salt)->len,
                                  (uint32_t)iterations, dk, (size_t)key_len)
            : 0;
    if (ok) {
      char *dk_hex = malloc((size_t)key_len * 2 + 1);
      HexEncodeC(dk, key_len, dk_hex);
      PUSH(ValStr(dk_hex));
      free(dk_hex);
    } else {
      PUSH(ValNull());
    }
    free(dk);
    ValFree(&key_len_val);
    ValFree(&iter_val);
    ValFree(&salt);
    ValFree(&pwd);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Scrypt") == 0) {
    if (argc != 6) {
      fprintf(stderr, "Runtime error: Scrypt() expects 6 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue key_len_val = POP();
    AKSValue p_val = POP();
    AKSValue r_val = POP();
    AKSValue n_val = POP();
    AKSValue salt = POP();
    AKSValue pwd = POP();
    if (ValKind(pwd) != VALSTR || ValKind(salt) != VALSTR ||
        ValKind(n_val) != VALINT || ValKind(r_val) != VALINT ||
        ValKind(p_val) != VALINT || ValKind(key_len_val) != VALINT) {
      fprintf(stderr, "Runtime error: Scrypt() invalid argument types\n");
      ValFree(&key_len_val);
      ValFree(&p_val);
      ValFree(&r_val);
      ValFree(&n_val);
      ValFree(&salt);
      ValFree(&pwd);
      return -1;
    }
    uint64_t N = (uint64_t)ValToInt(n_val);
    uint32_t r = (uint32_t)ValToInt(r_val);
    uint32_t p = (uint32_t)ValToInt(p_val);
    size_t key_len = (size_t)ValToInt(key_len_val);
    uint8_t *dk = malloc(key_len);
    int res = CryptoScrypt((const uint8_t *)ValToStrPtr(pwd)->data,
                           ValToStrPtr(pwd)->len,
                           (const uint8_t *)ValToStrPtr(salt)->data,
                           ValToStrPtr(salt)->len, N, r, p, dk, key_len);
    if (res) {
      char *dk_hex = malloc(key_len * 2 + 1);
      HexEncodeC(dk, key_len, dk_hex);
      PUSH(ValStr(dk_hex));
      free(dk_hex);
    } else {
      PUSH(ValNull());
    }
    free(dk);
    ValFree(&key_len_val);
    ValFree(&p_val);
    ValFree(&r_val);
    ValFree(&n_val);
    ValFree(&salt);
    ValFree(&pwd);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Argon2") == 0) {
    if (argc != 7) {
      fprintf(stderr, "Runtime error: Argon2() expects 7 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue type_val = POP();
    AKSValue key_len_val = POP();
    AKSValue p_val = POP();
    AKSValue t_val = POP();
    AKSValue m_val = POP();
    AKSValue salt = POP();
    AKSValue pwd = POP();
    if (ValKind(pwd) != VALSTR || ValKind(salt) != VALSTR ||
        ValKind(m_val) != VALINT || ValKind(t_val) != VALINT ||
        ValKind(p_val) != VALINT || ValKind(key_len_val) != VALINT ||
        ValKind(type_val) != VALSTR) {
      fprintf(stderr, "Runtime error: Argon2() invalid argument types\n");
      ValFree(&type_val);
      ValFree(&key_len_val);
      ValFree(&p_val);
      ValFree(&t_val);
      ValFree(&m_val);
      ValFree(&salt);
      ValFree(&pwd);
      return -1;
    }
    uint32_t m_cost = (uint32_t)ValToInt(m_val);
    uint32_t t_cost = (uint32_t)ValToInt(t_val);
    uint32_t parallelism = (uint32_t)ValToInt(p_val);
    size_t key_len = (size_t)ValToInt(key_len_val);
    const char *type = ValToStrPtr(type_val)->data;
    uint8_t *dk = malloc(key_len);
    int res = CryptoArgon2(
        (const uint8_t *)ValToStrPtr(pwd)->data, ValToStrPtr(pwd)->len,
        (const uint8_t *)ValToStrPtr(salt)->data, ValToStrPtr(salt)->len,
        m_cost, t_cost, parallelism, dk, key_len, type);
    if (res) {
      char *dk_hex = malloc(key_len * 2 + 1);
      HexEncodeC(dk, key_len, dk_hex);
      PUSH(ValStr(dk_hex));
      free(dk_hex);
    } else {
      PUSH(ValNull());
    }
    free(dk);
    ValFree(&type_val);
    ValFree(&key_len_val);
    ValFree(&p_val);
    ValFree(&t_val);
    ValFree(&m_val);
    ValFree(&salt);
    ValFree(&pwd);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "RSAKeygen") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: RSAKeygen() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue key_size_val = POP();
    if (ValKind(key_size_val) != VALINT) {
      fprintf(stderr,
              "Runtime error: RSAKeygen() argument must be an integer\n");
      ValFree(&key_size_val);
      return -1;
    }
    int key_size = (int)ValToInt(key_size_val);
    char *pub_pem = NULL;
    char *priv_pem = NULL;
    int res = RSAGenerateKeys(key_size, &pub_pem, &priv_pem);
    if (res) {
      AKSValue struct_val = ValStruct("RsaKeyPair");
      AKSStruct *s = ValToObj(struct_val);
      s->fieldcount = 2;
      s->fieldnames = malloc(2 * sizeof(char *));
      s->fieldnames[0] = strdup("public_key");
      s->fieldnames[1] = strdup("private_key");
      s->fieldvals = malloc(2 * sizeof(AKSValue));
      s->fieldvals[0] = ValStr(pub_pem);
      s->fieldvals[1] = ValStr(priv_pem);
      PUSH(struct_val);
      free(pub_pem);
      free(priv_pem);
    } else {
      PUSH(ValNull());
    }
    ValFree(&key_size_val);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "RSASign") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: RSASign() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue msg = POP();
    AKSValue priv_key = POP();
    if (ValKind(priv_key) != VALSTR || ValKind(msg) != VALSTR) {
      fprintf(stderr, "Runtime error: RSASign() invalid argument types\n");
      ValFree(&msg);
      ValFree(&priv_key);
      return -1;
    }
    AKSSHA256CTX sha_ctx;
    uint8_t digest[32];
    Sha256Init(&sha_ctx);
    Sha256Update(&sha_ctx, (const uint8_t *)ValToStrPtr(msg)->data,
                 ValToStrPtr(msg)->len);
    Sha256Final(&sha_ctx, digest);
    size_t sig_len = 1024;
    uint8_t *sig = malloc(sig_len);
    int res =
        RSASignData(ValToStrPtr(priv_key)->data, digest, 32, sig, &sig_len);
    if (res) {
      char *sig_hex = malloc(sig_len * 2 + 1);
      HexEncodeC(sig, sig_len, sig_hex);
      PUSH(ValStr(sig_hex));
      free(sig_hex);
    } else {
      PUSH(ValNull());
    }
    free(sig);
    ValFree(&msg);
    ValFree(&priv_key);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "RSAVerify") == 0) {
    if (argc != 3) {
      fprintf(stderr,
              "Runtime error: RSAVerify() expects 3 arguments, got %d\n", argc);
      return -1;
    }
    AKSValue sig_hex = POP();
    AKSValue msg = POP();
    AKSValue pub_key = POP();
    if (ValKind(pub_key) != VALSTR || ValKind(msg) != VALSTR ||
        ValKind(sig_hex) != VALSTR) {
      fprintf(stderr, "Runtime error: RSAVerify() invalid argument types\n");
      ValFree(&sig_hex);
      ValFree(&msg);
      ValFree(&pub_key);
      return -1;
    }
    AKSSHA256CTX sha_ctx;
    uint8_t digest[32];
    Sha256Init(&sha_ctx);
    Sha256Update(&sha_ctx, (const uint8_t *)ValToStrPtr(msg)->data,
                 ValToStrPtr(msg)->len);
    Sha256Final(&sha_ctx, digest);
    size_t sig_len = strlen(ValToStrPtr(sig_hex)->data) / 2;
    uint8_t *sig = malloc(sig_len > 0 ? sig_len : 1);
    HexDecodeC(ValToStrPtr(sig_hex)->data, sig);
    int res =
        RSAVerifyData(ValToStrPtr(pub_key)->data, digest, 32, sig, sig_len);
    PUSH(ValBool(res));
    free(sig);
    ValFree(&sig_hex);
    ValFree(&msg);
    ValFree(&pub_key);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ECDSAKeygen") == 0) {
    char *pub_pem = NULL;
    char *priv_pem = NULL;
    int res = ECCGenerateKeys(BCRYPT_ECDSA_P256_ALGORITHM, NULL, 0, 0, 256,
                              &pub_pem, &priv_pem);
    if (res) {
      AKSValue struct_val = ValStruct("EcdsaKeyPair");
      AKSStruct *s = ValToObj(struct_val);
      s->fieldcount = 2;
      s->fieldnames = malloc(2 * sizeof(char *));
      s->fieldnames[0] = strdup("public_key");
      s->fieldnames[1] = strdup("private_key");
      s->fieldvals = malloc(2 * sizeof(AKSValue));
      s->fieldvals[0] = ValStr(pub_pem);
      s->fieldvals[1] = ValStr(priv_pem);
      PUSH(struct_val);
      free(pub_pem);
      free(priv_pem);
    } else {
      PUSH(ValNull());
    }
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ECDSASign") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: ECDSASign() expects 2 arguments, got %d\n", argc);
      return -1;
    }
    AKSValue msg = POP();
    AKSValue priv_key = POP();
    if (ValKind(priv_key) != VALSTR || ValKind(msg) != VALSTR) {
      fprintf(stderr, "Runtime error: ECDSASign() invalid argument types\n");
      ValFree(&msg);
      ValFree(&priv_key);
      return -1;
    }
    AKSSHA256CTX sha_ctx;
    uint8_t digest[32];
    Sha256Init(&sha_ctx);
    Sha256Update(&sha_ctx, (const uint8_t *)ValToStrPtr(msg)->data,
                 ValToStrPtr(msg)->len);
    Sha256Final(&sha_ctx, digest);
    size_t sig_len = 1024;
    uint8_t *sig = malloc(sig_len);
    int res =
        ECCSignData(BCRYPT_ECDSA_P256_ALGORITHM, NULL,
                    ValToStrPtr(priv_key)->data, digest, 32, sig, &sig_len);
    if (res) {
      char *sig_hex = malloc(sig_len * 2 + 1);
      HexEncodeC(sig, sig_len, sig_hex);
      PUSH(ValStr(sig_hex));
      free(sig_hex);
    } else {
      PUSH(ValNull());
    }
    free(sig);
    ValFree(&msg);
    ValFree(&priv_key);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ECDSAVerify") == 0) {
    if (argc != 3) {
      fprintf(stderr,
              "Runtime error: ECDSAVerify() expects 3 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue sig_hex = POP();
    AKSValue msg = POP();
    AKSValue pub_key = POP();
    if (ValKind(pub_key) != VALSTR || ValKind(msg) != VALSTR ||
        ValKind(sig_hex) != VALSTR) {
      fprintf(stderr, "Runtime error: ECDSAVerify() invalid argument types\n");
      ValFree(&sig_hex);
      ValFree(&msg);
      ValFree(&pub_key);
      return -1;
    }
    AKSSHA256CTX sha_ctx;
    uint8_t digest[32];
    Sha256Init(&sha_ctx);
    Sha256Update(&sha_ctx, (const uint8_t *)ValToStrPtr(msg)->data,
                 ValToStrPtr(msg)->len);
    Sha256Final(&sha_ctx, digest);
    size_t sig_len = strlen(ValToStrPtr(sig_hex)->data) / 2;
    uint8_t *sig = malloc(sig_len > 0 ? sig_len : 1);
    HexDecodeC(ValToStrPtr(sig_hex)->data, sig);
    int res =
        ECCVerifyData(BCRYPT_ECDSA_P256_ALGORITHM, NULL,
                      ValToStrPtr(pub_key)->data, digest, 32, sig, sig_len);
    PUSH(ValBool(res));
    free(sig);
    ValFree(&sig_hex);
    ValFree(&msg);
    ValFree(&pub_key);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Ed25519Keygen") == 0) {
    char *pub_pem = NULL;
    char *priv_pem = NULL;
    int res = ECCGenerateKeys(BCRYPT_ECDSA_ALGORITHM, BCRYPT_ECC_CURVE_25519, 0,
                              0, 255, &pub_pem, &priv_pem);
    if (res) {
      AKSValue struct_val = ValStruct("Ed25519KeyPair");
      AKSStruct *s = ValToObj(struct_val);
      s->fieldcount = 2;
      s->fieldnames = malloc(2 * sizeof(char *));
      s->fieldnames[0] = strdup("public_key");
      s->fieldnames[1] = strdup("private_key");
      s->fieldvals = malloc(2 * sizeof(AKSValue));
      s->fieldvals[0] = ValStr(pub_pem);
      s->fieldvals[1] = ValStr(priv_pem);
      PUSH(struct_val);
      free(pub_pem);
      free(priv_pem);
    } else {
      PUSH(ValNull());
    }
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Ed25519Sign") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: Ed25519Sign() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue msg = POP();
    AKSValue priv_key = POP();
    if (ValKind(priv_key) != VALSTR || ValKind(msg) != VALSTR) {
      fprintf(stderr, "Runtime error: Ed25519Sign() invalid argument types\n");
      ValFree(&msg);
      ValFree(&priv_key);
      return -1;
    }
    AKSSHA256CTX sha_ctx;
    uint8_t digest[32];
    Sha256Init(&sha_ctx);
    Sha256Update(&sha_ctx, (const uint8_t *)ValToStrPtr(msg)->data,
                 ValToStrPtr(msg)->len);
    Sha256Final(&sha_ctx, digest);
    size_t sig_len = 1024;
    uint8_t *sig = malloc(sig_len);
    int res =
        ECCSignData(BCRYPT_ECDSA_ALGORITHM, BCRYPT_ECC_CURVE_25519,
                    ValToStrPtr(priv_key)->data, digest, 32, sig, &sig_len);
    if (res) {
      char *sig_hex = malloc(sig_len * 2 + 1);
      HexEncodeC(sig, sig_len, sig_hex);
      PUSH(ValStr(sig_hex));
      free(sig_hex);
    } else {
      PUSH(ValNull());
    }
    free(sig);
    ValFree(&msg);
    ValFree(&priv_key);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Ed25519Verify") == 0) {
    if (argc != 3) {
      fprintf(stderr,
              "Runtime error: Ed25519Verify() expects 3 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue sig_hex = POP();
    AKSValue msg = POP();
    AKSValue pub_key = POP();
    if (ValKind(pub_key) != VALSTR || ValKind(msg) != VALSTR ||
        ValKind(sig_hex) != VALSTR) {
      fprintf(stderr,
              "Runtime error: Ed25519Verify() invalid argument types\n");
      ValFree(&sig_hex);
      ValFree(&msg);
      ValFree(&pub_key);
      return -1;
    }
    AKSSHA256CTX sha_ctx;
    uint8_t digest[32];
    Sha256Init(&sha_ctx);
    Sha256Update(&sha_ctx, (const uint8_t *)ValToStrPtr(msg)->data,
                 ValToStrPtr(msg)->len);
    Sha256Final(&sha_ctx, digest);
    size_t sig_len = strlen(ValToStrPtr(sig_hex)->data) / 2;
    uint8_t *sig = malloc(sig_len > 0 ? sig_len : 1);
    HexDecodeC(ValToStrPtr(sig_hex)->data, sig);
    int res =
        ECCVerifyData(BCRYPT_ECDSA_ALGORITHM, BCRYPT_ECC_CURVE_25519,
                      ValToStrPtr(pub_key)->data, digest, 32, sig, sig_len);
    PUSH(ValBool(res));
    free(sig);
    ValFree(&sig_hex);
    ValFree(&msg);
    ValFree(&pub_key);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "X25519Keygen") == 0) {
    char pub_hex[65], priv_hex[65];
    int res = Curve25519GenerateHex(BCRYPT_ECDH_ALGORITHM, pub_hex, priv_hex);
    if (res) {
      AKSValue struct_val = ValStruct("X25519KeyPair");
      AKSStruct *s = ValToObj(struct_val);
      s->fieldcount = 2;
      s->fieldnames = malloc(2 * sizeof(char *));
      s->fieldnames[0] = strdup("public_key");
      s->fieldnames[1] = strdup("private_key");
      s->fieldvals = malloc(2 * sizeof(AKSValue));
      s->fieldvals[0] = ValStr(pub_hex);
      s->fieldvals[1] = ValStr(priv_hex);
      PUSH(struct_val);
    } else {
      PUSH(ValNull());
    }
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "X25519DH") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: X25519DH() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue peer_pub = POP();
    AKSValue priv_key = POP();
    if (ValKind(priv_key) != VALSTR || ValKind(peer_pub) != VALSTR) {
      fprintf(stderr, "Runtime error: X25519DH() invalid argument types\n");
      ValFree(&peer_pub);
      ValFree(&priv_key);
      return -1;
    }
    char secret_hex[65];
    int res = X25519SharedSecret(ValToStrPtr(priv_key)->data,
                                 ValToStrPtr(peer_pub)->data, secret_hex);
    if (res) {
      PUSH(ValStr(secret_hex));
    } else {
      PUSH(ValNull());
    }
    ValFree(&peer_pub);
    ValFree(&priv_key);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SecureRandom") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: SecureRandom() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue size_val = POP();
    if (ValKind(size_val) != VALINT) {
      fprintf(stderr,
              "Runtime error: SecureRandom() argument must be an integer\n");
      ValFree(&size_val);
      return -1;
    }
    int size = (int)ValToInt(size_val);
    uint8_t *buf = malloc(size > 0 ? size : 1);
    int res = CryptoSecureRandom(buf, size);
    if (res) {
      char *hex = malloc(size * 2 + 1);
      HexEncodeC(buf, size, hex);
      PUSH(ValStr(hex));
      free(hex);
    } else {
      PUSH(ValNull());
    }
    free(buf);
    ValFree(&size_val);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HexEncode") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: HexEncode() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: HexEncode() argument must be a string\n");
      ValFree(&arg);
      return -1;
    }
    size_t len = ValToStrPtr(arg)->len;
    char *hex = malloc(len * 2 + 1);
    HexEncodeC((const uint8_t *)ValToStrPtr(arg)->data, len, hex);
    PUSH(ValStr(hex));
    free(hex);
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HexDecode") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: HexDecode() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: HexDecode() argument must be a string\n");
      ValFree(&arg);
      return -1;
    }
    const char *hex = ValToStrPtr(arg)->data;
    size_t hex_len = strlen(hex);
    size_t bin_len = hex_len / 2;
    uint8_t *bin = malloc(bin_len + 1);
    int res = HexDecodeC(hex, bin);
    if (res) {
      bin[bin_len] = '\0';
      PUSH(ValStrLen((const char *)bin, (int)bin_len));
      free(bin);
    } else {
      free(bin);
      PUSH(ValNull());
    }
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "B64Enc") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: B64Enc() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: B64Enc() argument must be a string\n");
      ValFree(&arg);
      return -1;
    }
    char *enc = Base64EncodeStr((const uint8_t *)ValToStrPtr(arg)->data,
                                ValToStrPtr(arg)->len);
    if (enc) {
      PUSH(ValStr(enc));
      free(enc);
    } else {
      PUSH(ValNull());
    }
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "B64Dec") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: B64Dec() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: B64Dec() argument must be a string\n");
      ValFree(&arg);
      return -1;
    }
    size_t outlen = 0;
    uint8_t *dec = Base64DecodeStr(ValToStrPtr(arg)->data, &outlen);
    if (dec) {
      PUSH(ValStrLen((const char *)dec, (int)outlen));
      free(dec);
    } else {
      PUSH(ValNull());
    }
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "UrlEnc") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: UrlEnc() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: UrlEnc() argument must be a string\n");
      ValFree(&arg);
      return -1;
    }
    char *enc = UrlEncodeStr(ValToStrPtr(arg)->data);
    if (enc) {
      PUSH(ValStr(enc));
      free(enc);
    } else {
      PUSH(ValNull());
    }
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "UrlDec") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: UrlDec() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: UrlDec() argument must be a string\n");
      ValFree(&arg);
      return -1;
    }
    char *dec = UrlDecodeStr(ValToStrPtr(arg)->data);
    if (dec) {
      PUSH(ValStr(dec));
      free(dec);
    } else {
      PUSH(ValNull());
    }
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }

#undef PUSH
#undef POP
  return 0;
}
