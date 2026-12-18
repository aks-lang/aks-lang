// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "sec_re.h"
#include "vm_stdlib.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define POP() (*--(*stacktopptr))
#define PUSH(v) do { *((*stacktopptr)++) = (v); } while (0)

static int ReReadBytesArg(AKSValue v, const uint8_t **out_ptr, size_t *out_len,
                          uint8_t **out_owned) {
  *out_ptr = NULL;
  *out_len = 0;
  *out_owned = NULL;
  if (ValKind(v) == VALSTR && ValToStrPtr(v)) {
    AKSString *s = ValToStrPtr(v);
    *out_ptr = (const uint8_t *)s->data;
    *out_len = (size_t)s->len;
    return 1;
  }
  if (ValKind(v) == VALARR && ValToArr(v)) {
    AKSArray *a = ValToArr(v);
    size_t n = (size_t)(a->count > 0 ? a->count : 0);
    uint8_t *buf = (uint8_t *)malloc(n > 0 ? n : 1u);
    if (!buf) return 0;
    for (size_t i = 0; i < n; i++) {
      buf[i] = (uint8_t)(ValToInt(a->items[i]) & 0xFF);
    }
    *out_ptr = buf;
    *out_len = n;
    *out_owned = buf;
    return 1;
  }
  return 0;
}

static size_t ReStrnlen(const char *s, size_t maxn) {
  size_t n = 0;
  while (s && n < maxn && s[n]) n++;
  return n;
}

static uint16_t ReRd16(const uint8_t *p, int be) {
  return be ? (uint16_t)(((uint16_t)p[0] << 8) | p[1])
            : (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t ReRd32(const uint8_t *p, int be) {
  return be ? (((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
               ((uint32_t)p[2] << 8) | p[3])
            : ((uint32_t)p[0] | ((uint32_t)p[1] << 8) |
               ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24));
}

static uint64_t ReRd64(const uint8_t *p, int be) {
  uint64_t a = ReRd32(p, be), b = ReRd32(p + 4, be);
  return be ? ((a << 32) | b) : (a | (b << 32));
}

static double ReEntropy(const uint8_t *buf, size_t len) {
  if (!buf || len == 0) return 0.0;
  size_t freq[256] = {0};
  for (size_t i = 0; i < len; i++) freq[buf[i]]++;
  double ent = 0.0, dl = (double)len;
  for (int i = 0; i < 256; i++) {
    if (!freq[i]) continue;
    double p = (double)freq[i] / dl;
    ent -= p * log2(p);
  }
  return ent;
}

static void ArrAppend(AKSArray *arr, AKSValue v) {
  if (arr->count >= arr->capacity) AksArrayEnsureCapacity(arr, arr->count + 1);
  arr->items[arr->count++] = v;
}

static void AddSecObj(AKSArray *arr, const char *name, uint64_t vaddr,
                      uint64_t off, uint64_t sz, double ent, const char *rwx) {
  AKSValue sv = ValStruct("BinSection");
  AKSStruct *s = ValToObj(sv);
  AKSValue fn = ValStr(name ? name : "");
  AksStructAppendField(s, "name", fn);
  AksStructAppendField(s, "vaddr", ValInt((int64_t)(vaddr & 0x00007FFFFFFFFFFFULL)));
  AksStructAppendField(s, "offset", ValInt((int64_t)off));
  AksStructAppendField(s, "size", ValInt((int64_t)sz));
  AksStructAppendField(s, "entropy", ValFloat(ent));
  AKSValue fr = ValStr(rwx ? rwx : "---");
  AksStructAppendField(s, "rwx", fr);
  ArrAppend(arr, sv);
}

static uint64_t PeRvaToOff(const uint8_t *buf, size_t len, uint32_t sec_tbl,
                           uint16_t nsec, uint32_t rva) {
  for (uint16_t i = 0; i < nsec; i++) {
    size_t sh = (size_t)sec_tbl + (size_t)i * 40u;
    if (sh + 40u > len) break;
    uint32_t vsize = ReRd32(buf + sh + 8, 0);
    uint32_t vaddr = ReRd32(buf + sh + 12, 0);
    uint32_t rsize = ReRd32(buf + sh + 16, 0);
    uint32_t rptr = ReRd32(buf + sh + 20, 0);
    uint32_t span = vsize > rsize ? vsize : rsize;
    if (rva >= vaddr && rva < vaddr + span) {
      uint64_t off = (uint64_t)rptr + (uint64_t)(rva - vaddr);
      return off < len ? off : UINT64_MAX;
    }
  }
  return rva < len ? (uint64_t)rva : UINT64_MAX;
}

static int ParsePeHeaders(const uint8_t *buf, size_t len, uint32_t *out_sec_tbl,
                          uint16_t *out_nsec, int *out_pe64, uint32_t *out_dd) {
  if (len < 64 || buf[0] != 'M' || buf[1] != 'Z') return 0;
  uint32_t lfanew = ReRd32(buf + 60, 0);
  if ((uint64_t)lfanew + 24u > len || memcmp(buf + lfanew, "PE\0\0", 4) != 0) return 0;
  uint16_t nsec = ReRd16(buf + lfanew + 6, 0);
  uint16_t optsz = ReRd16(buf + lfanew + 20, 0);
  uint32_t optoff = lfanew + 24u;
  if ((uint64_t)optoff + optsz > len || optsz < 96u) return 0;
  uint16_t magic = ReRd16(buf + optoff, 0);
  int pe64 = (magic == 0x020bu);
  uint32_t dd = optoff + (pe64 ? 112u : 96u);
  if (out_sec_tbl) *out_sec_tbl = optoff + optsz;
  if (out_nsec) *out_nsec = nsec;
  if (out_pe64) *out_pe64 = pe64;
  if (out_dd) *out_dd = dd;
  return 1;
}

static AKSValue ExtractSections(const uint8_t *buf, size_t len) {
  AKSValue arrv = ValArr(8);
  AKSArray *arr = ValToArr(arrv);
  if (len >= 52 && buf[0] == 0x7Fu && buf[1] == 'E' && buf[2] == 'L' && buf[3] == 'F') {
    int cls = buf[4], be = (buf[5] == 2);
    if (cls == 2 && len >= 64) {
      uint64_t shoff = ReRd64(buf + 40, be);
      uint16_t shent = ReRd16(buf + 58, be), shnum = ReRd16(buf + 60, be), strndx = ReRd16(buf + 62, be);
      uint64_t stroff = 0, strsz = 0;
      if (strndx < shnum && shent >= 64 && shoff + (uint64_t)strndx * shent + 64 <= len) {
        uint64_t st = shoff + (uint64_t)strndx * shent;
        stroff = ReRd64(buf + st + 24, be); strsz = ReRd64(buf + st + 32, be);
      }
      for (uint16_t i = 0; i < shnum && shent >= 64 && i < 256; i++) {
        uint64_t sh = shoff + (uint64_t)i * shent;
        if (sh + 64 > len) break;
        uint32_t noff = ReRd32(buf + sh, be);
        uint64_t flags = ReRd64(buf + sh + 8, be);
        uint64_t addr = ReRd64(buf + sh + 16, be);
        uint64_t off = ReRd64(buf + sh + 24, be);
        uint64_t sz = ReRd64(buf + sh + 32, be);
        char nm[64] = {0};
        if (strsz > 0 && noff < strsz && stroff + noff < len) {
          size_t sl = ReStrnlen((const char *)(buf + stroff + noff), len - (size_t)(stroff + noff));
          if (sl > 63) sl = 63;
          memcpy(nm, buf + stroff + noff, sl);
        }
        char rwx[4] = {
          (flags & 2u) ? 'r' : '-',
          (flags & 1u) ? 'w' : '-',
          (flags & 4u) ? 'x' : '-', 0
        };
        double ent = (off < len && off + sz <= len && sz > 0) ? ReEntropy(buf + off, (size_t)sz) : 0.0;
        if (nm[0] || sz > 0) AddSecObj(arr, nm, addr, off, sz, ent, rwx);
      }
    }
  } else {
    uint32_t sec_tbl = 0, dd = 0; uint16_t nsec = 0; int pe64 = 0;
    if (ParsePeHeaders(buf, len, &sec_tbl, &nsec, &pe64, &dd)) {
      for (uint16_t i = 0; i < nsec && i < 256; i++) {
        size_t sh = (size_t)sec_tbl + (size_t)i * 40u;
        if (sh + 40u > len) break;
        char nm[9] = {0}; memcpy(nm, buf + sh, 8);
        uint32_t va = ReRd32(buf + sh + 12, 0), rsz = ReRd32(buf + sh + 16, 0);
        uint32_t rptr = ReRd32(buf + sh + 20, 0), ch = ReRd32(buf + sh + 36, 0);
        char rwx[4] = {
          (ch & 0x40000000u) ? 'r' : '-',
          (ch & 0x80000000u) ? 'w' : '-',
          (ch & 0x20000000u) ? 'x' : '-', 0
        };
        double ent = (rptr < len && (uint64_t)rptr + rsz <= len && rsz > 0) ? ReEntropy(buf + rptr, rsz) : 0.0;
        AddSecObj(arr, nm, va, rptr, rsz, ent, rwx);
      }
    } else if (len >= 32 && (ReRd32(buf, 0) == 0xfeedfacfu || ReRd32(buf, 0) == 0xcffaedfeu)) {
      int be = (ReRd32(buf, 0) == 0xcffaedfeu);
      uint32_t ncmds = ReRd32(buf + 16, be);
      size_t off = 32;
      for (uint32_t c = 0; c < ncmds && off + 8 <= len; c++) {
        uint32_t cmd = ReRd32(buf + off, be), cmdsz = ReRd32(buf + off + 4, be);
        if (cmdsz < 8 || off + cmdsz > len) break;
        if (cmd == 0x19u && cmdsz >= 72) {
          uint32_t ns = ReRd32(buf + off + 64, be);
          size_t sp = off + 72;
          for (uint32_t s = 0; s < ns && sp + 80 <= off + cmdsz; s++, sp += 80) {
            char nm[17] = {0}; memcpy(nm, buf + sp, 16);
            uint64_t va = ReRd64(buf + sp + 32, be), sz = ReRd64(buf + sp + 40, be);
            uint32_t foff = ReRd32(buf + sp + 48, be), fl = ReRd32(buf + sp + 64, be);
            char rwx[4] = {'r', (fl & 0x80000400u) ? '-' : 'w', (fl & 0x80000400u) ? 'x' : '-', 0};
            double ent = (foff < len && (uint64_t)foff + sz <= len && sz > 0) ? ReEntropy(buf + foff, (size_t)sz) : 0.0;
            AddSecObj(arr, nm, va, foff, sz, ent, rwx);
          }
        }
        off += cmdsz;
      }
    }
  }
  return arrv;
}

static AKSValue ExtractImports(const uint8_t *buf, size_t len) {
  AKSValue arrv = ValArr(8);
  AKSArray *arr = ValToArr(arrv);
  uint32_t sec_tbl = 0, dd = 0; uint16_t nsec = 0; int pe64 = 0;
  if (ParsePeHeaders(buf, len, &sec_tbl, &nsec, &pe64, &dd) && dd + 16u <= len) {
    uint32_t imp_rva = ReRd32(buf + dd + 8, 0), imp_sz = ReRd32(buf + dd + 12, 0);
    if (imp_rva && imp_sz >= 20u) {
      uint64_t off = PeRvaToOff(buf, len, sec_tbl, nsec, imp_rva);
      while (off != UINT64_MAX && off + 20u <= len && arr->count < 1024) {
        uint32_t ilt_rva = ReRd32(buf + off, 0);
        uint32_t name_rva = ReRd32(buf + off + 12, 0);
        uint32_t iat_rva = ReRd32(buf + off + 16, 0);
        if (!ilt_rva && !name_rva && !iat_rva) break;
        uint64_t noff = PeRvaToOff(buf, len, sec_tbl, nsec, name_rva);
        char dll[128] = "unknown";
        if (noff != UINT64_MAX && noff < len) {
          size_t dl = ReStrnlen((const char *)(buf + noff), len - (size_t)noff);
          if (dl > 127) dl = 127;
          memcpy(dll, buf + noff, dl); dll[dl] = '\0';
        }
        uint32_t tbl_rva = ilt_rva ? ilt_rva : iat_rva;
        uint64_t toff = PeRvaToOff(buf, len, sec_tbl, nsec, tbl_rva);
        size_t step = pe64 ? 8u : 4u;
        int any_fn = 0;
        while (toff != UINT64_MAX && toff + step <= len && arr->count < 1024) {
          uint64_t thunk = pe64 ? ReRd64(buf + toff, 0) : (uint64_t)ReRd32(buf + toff, 0);
          if (!thunk) break;
          uint64_t ord_flag = pe64 ? (1ULL << 63) : (1ULL << 31);
          char entry[256];
          if (thunk & ord_flag) {
            snprintf(entry, sizeof(entry), "%s!#%llu", dll, (unsigned long long)(thunk & 0xFFFFULL));
            ArrAppend(arr, ValStr(entry)); any_fn = 1;
          } else {
            uint64_t hnoff = PeRvaToOff(buf, len, sec_tbl, nsec, (uint32_t)(thunk & 0x7FFFFFFFULL));
            if (hnoff != UINT64_MAX && hnoff + 3u <= len) {
              size_t fl = ReStrnlen((const char *)(buf + hnoff + 2u), len - (size_t)(hnoff + 2u));
              if (fl > 120) fl = 120;
              char fn[128]; memcpy(fn, buf + hnoff + 2u, fl); fn[fl] = '\0';
              snprintf(entry, sizeof(entry), "%s!%s", dll, fn);
              ArrAppend(arr, ValStr(entry)); any_fn = 1;
            }
          }
          toff += step;
        }
        if (!any_fn) ArrAppend(arr, ValStr(dll));
        off += 20u;
      }
    }
  } else if (len >= 64 && buf[0] == 0x7Fu && buf[1] == 'E' && buf[2] == 'L' && buf[3] == 'F' && buf[4] == 2) {
    int be = (buf[5] == 2);
    uint64_t shoff = ReRd64(buf + 40, be);
    uint16_t shent = ReRd16(buf + 58, be), shnum = ReRd16(buf + 60, be);
    for (uint16_t i = 0; i < shnum && shent >= 64 && arr->count < 1024; i++) {
      uint64_t sh = shoff + (uint64_t)i * shent;
      if (sh + 64 > len) break;
      uint32_t stype = ReRd32(buf + sh + 4, be);
      if (stype != 11u) continue; /* SHT_DYNSYM */
      uint64_t syoff = ReRd64(buf + sh + 24, be), sysz = ReRd64(buf + sh + 32, be);
      uint32_t slink = ReRd32(buf + sh + 40, be);
      if (slink >= shnum || shoff + (uint64_t)slink * shent + 64 > len) continue;
      uint64_t strh = shoff + (uint64_t)slink * shent;
      uint64_t stroff = ReRd64(buf + strh + 24, be), strsz = ReRd64(buf + strh + 32, be);
      for (uint64_t p = 0; p + 24 <= sysz && syoff + p + 24 <= len && arr->count < 1024; p += 24) {
        uint32_t noff = ReRd32(buf + syoff + p, be);
        uint16_t shndx = ReRd16(buf + syoff + p + 6, be);
        if (shndx == 0 && noff > 0 && noff < strsz && stroff + noff < len) {
          size_t nl = ReStrnlen((const char *)(buf + stroff + noff), len - (size_t)(stroff + noff));
          if (nl > 0) {
            if (nl > 127) nl = 127;
            char nm[128]; memcpy(nm, buf + stroff + noff, nl); nm[nl] = '\0';
            ArrAppend(arr, ValStr(nm));
          }
        }
      }
    }
  } else if (len >= 32 && (ReRd32(buf, 0) == 0xfeedfacfu || ReRd32(buf, 0) == 0xcffaedfeu)) {
    int be = (ReRd32(buf, 0) == 0xcffaedfeu);
    uint32_t ncmds = ReRd32(buf + 16, be);
    size_t off = 32;
    for (uint32_t c = 0; c < ncmds && off + 8 <= len && arr->count < 1024; c++) {
      uint32_t cmd = ReRd32(buf + off, be), cmdsz = ReRd32(buf + off + 4, be);
      if (cmdsz < 8 || off + cmdsz > len) break;
      if ((cmd == 0x0Cu || cmd == 0x18u || cmd == 0x80000018u) && cmdsz > 24) {
        uint32_t noff = ReRd32(buf + off + 8, be);
        if (noff < cmdsz && off + noff < len) {
          size_t dl = ReStrnlen((const char *)(buf + off + noff), cmdsz - noff);
          if (dl > 0) {
            if (dl > 200) dl = 200;
            char nm[204]; memcpy(nm, buf + off + noff, dl); nm[dl] = '\0';
            ArrAppend(arr, ValStr(nm));
          }
        }
      }
      off += cmdsz;
    }
  }
  return arrv;
}

static void AddExportObj(AKSArray *arr, const char *name, uint64_t addr) {
  AKSValue sv = ValStruct("BinSymbol");
  AKSStruct *s = ValToObj(sv);
  AKSValue fn = ValStr(name ? name : "");
  AksStructAppendField(s, "name", fn);
  AksStructAppendField(s, "addr", ValInt((int64_t)(addr & 0x00007FFFFFFFFFFFULL)));
  ArrAppend(arr, sv);
}

static AKSValue ExtractExports(const uint8_t *buf, size_t len) {
  AKSValue arrv = ValArr(8);
  AKSArray *arr = ValToArr(arrv);
  uint32_t sec_tbl = 0, dd = 0; uint16_t nsec = 0; int pe64 = 0;
  if (ParsePeHeaders(buf, len, &sec_tbl, &nsec, &pe64, &dd) && dd + 8u <= len) {
    uint32_t exp_rva = ReRd32(buf + dd, 0), exp_sz = ReRd32(buf + dd + 4, 0);
    if (exp_rva && exp_sz >= 40u) {
      uint64_t off = PeRvaToOff(buf, len, sec_tbl, nsec, exp_rva);
      if (off != UINT64_MAX && off + 40u <= len) {
        uint32_t nnames = ReRd32(buf + off + 24, 0);
        uint32_t addr_rva = ReRd32(buf + off + 28, 0);
        uint32_t name_rva = ReRd32(buf + off + 32, 0);
        uint32_t ord_rva = ReRd32(buf + off + 36, 0);
        uint64_t aoff = PeRvaToOff(buf, len, sec_tbl, nsec, addr_rva);
        uint64_t noff = PeRvaToOff(buf, len, sec_tbl, nsec, name_rva);
        uint64_t ooff = PeRvaToOff(buf, len, sec_tbl, nsec, ord_rva);
        for (uint32_t i = 0; i < nnames && i < 1024; i++) {
          if (noff == UINT64_MAX || noff + (uint64_t)i * 4u + 4u > len) break;
          uint32_t srva = ReRd32(buf + noff + (uint64_t)i * 4u, 0);
          uint64_t soff = PeRvaToOff(buf, len, sec_tbl, nsec, srva);
          if (soff == UINT64_MAX || soff >= len) continue;
          size_t nl = ReStrnlen((const char *)(buf + soff), len - (size_t)soff);
          if (nl > 127) nl = 127;
          char nm[128]; memcpy(nm, buf + soff, nl); nm[nl] = '\0';
          uint64_t faddr = 0;
          if (ooff != UINT64_MAX && ooff + (uint64_t)i * 2u + 2u <= len && aoff != UINT64_MAX) {
            uint16_t ord = ReRd16(buf + ooff + (uint64_t)i * 2u, 0);
            if (aoff + (uint64_t)ord * 4u + 4u <= len) {
              faddr = ReRd32(buf + aoff + (uint64_t)ord * 4u, 0);
            }
          }
          AddExportObj(arr, nm, faddr);
        }
      }
    }
  } else if (len >= 64 && buf[0] == 0x7Fu && buf[1] == 'E' && buf[2] == 'L' && buf[3] == 'F' && buf[4] == 2) {
    int be = (buf[5] == 2);
    uint64_t shoff = ReRd64(buf + 40, be);
    uint16_t shent = ReRd16(buf + 58, be), shnum = ReRd16(buf + 60, be);
    for (uint16_t i = 0; i < shnum && shent >= 64 && arr->count < 1024; i++) {
      uint64_t sh = shoff + (uint64_t)i * shent;
      if (sh + 64 > len) break;
      uint32_t stype = ReRd32(buf + sh + 4, be);
      if (stype != 2u && stype != 11u) continue;
      uint64_t syoff = ReRd64(buf + sh + 24, be), sysz = ReRd64(buf + sh + 32, be);
      uint32_t slink = ReRd32(buf + sh + 40, be);
      if (slink >= shnum || shoff + (uint64_t)slink * shent + 64 > len) continue;
      uint64_t strh = shoff + (uint64_t)slink * shent;
      uint64_t stroff = ReRd64(buf + strh + 24, be), strsz = ReRd64(buf + strh + 32, be);
      for (uint64_t p = 0; p + 24 <= sysz && syoff + p + 24 <= len && arr->count < 1024; p += 24) {
        uint32_t noff = ReRd32(buf + syoff + p, be);
        uint8_t info = buf[syoff + p + 4];
        uint16_t shndx = ReRd16(buf + syoff + p + 6, be);
        uint64_t val = ReRd64(buf + syoff + p + 8, be);
        int bind = (info >> 4) & 0xF;
        if (shndx != 0 && (bind == 1 || bind == 2) && noff > 0 && noff < strsz && stroff + noff < len) {
          size_t nl = ReStrnlen((const char *)(buf + stroff + noff), len - (size_t)(stroff + noff));
          if (nl > 0) {
            if (nl > 127) nl = 127;
            char nm[128]; memcpy(nm, buf + stroff + noff, nl); nm[nl] = '\0';
            AddExportObj(arr, nm, val);
          }
        }
      }
    }
  }
  return arrv;
}

static AKSValue ExtractStrings(const uint8_t *buf, size_t len, int min_len) {
  if (min_len < 2) min_len = 2;
  AKSValue arrv = ValArr(16);
  AKSArray *arr = ValToArr(arrv);
  size_t i = 0;
  while (i < len && arr->count < 2048) {
    if (i + 3 < len && buf[i] >= 0x20 && buf[i] <= 0x7E && buf[i + 1] == 0 &&
        buf[i + 2] >= 0x20 && buf[i + 2] <= 0x7E && buf[i + 3] == 0) {
      size_t start = i, cnt = 0;
      char wbuf[514];
      while (i + 1 < len && buf[i] >= 0x20 && buf[i] <= 0x7E && buf[i + 1] == 0 && cnt < 512) {
        wbuf[cnt++] = (char)buf[i];
        i += 2;
      }
      if ((int)cnt >= min_len) {
        AKSValue sv = ValStruct("BinString");
        AKSStruct *s = ValToObj(sv);
        AksStructAppendField(s, "offset", ValInt((int64_t)start));
        AKSValue enc = ValStr("utf16le");
        AksStructAppendField(s, "encoding", enc);
        AKSValue val = ValStrLen(wbuf, (int)cnt);
        AksStructAppendField(s, "value", val);
        ArrAppend(arr, sv);
      }
    } else if (buf[i] >= 0x20 && buf[i] <= 0x7E) {
      size_t start = i;
      while (i < len && buf[i] >= 0x20 && buf[i] <= 0x7E && (i - start) < 512) i++;
      if ((int)(i - start) >= min_len) {
        AKSValue sv = ValStruct("BinString");
        AKSStruct *s = ValToObj(sv);
        AksStructAppendField(s, "offset", ValInt((int64_t)start));
        AKSValue enc = ValStr("ascii");
        AksStructAppendField(s, "encoding", enc);
        AKSValue val = ValStrLen((const char *)(buf + start), (int)(i - start));
        AksStructAppendField(s, "value", val);
        ArrAppend(arr, sv);
      }
    } else {
      i++;
    }
  }
  return arrv;
}

static int HexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static AKSValue YaraHexScan(const uint8_t *buf, size_t len, const char *pat) {
  AKSValue arrv = ValArr(8);
  AKSArray *arr = ValToArr(arrv);
  if (!buf || !pat) return arrv;
  uint8_t vals[256], masks[256];
  size_t plen = 0;
  for (const char *p = pat; *p && plen < 256; ) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (!*p) break;
    if (!p[1]) return arrv;
    if (p[0] == '?' && p[1] == '?') {
      vals[plen] = 0; masks[plen] = 0x00; plen++; p += 2;
    } else if (p[0] == '?') {
      int l = HexVal(p[1]); if (l < 0) return arrv;
      vals[plen] = (uint8_t)l; masks[plen] = 0x0F; plen++; p += 2;
    } else if (p[1] == '?') {
      int h = HexVal(p[0]); if (h < 0) return arrv;
      vals[plen] = (uint8_t)(h << 4); masks[plen] = 0xF0; plen++; p += 2;
    } else {
      int h = HexVal(p[0]), l = HexVal(p[1]);
      if (h < 0 || l < 0) return arrv;
      vals[plen] = (uint8_t)((h << 4) | l); masks[plen] = 0xFF; plen++; p += 2;
    }
  }
  if (plen == 0 || len < plen) return arrv;
  for (size_t i = 0; i + plen <= len && arr->count < 2048; i++) {
    if ((buf[i] & masks[0]) != (vals[0] & masks[0])) continue;
    int match = 1;
    for (size_t k = 1; k < plen; k++) {
      if ((buf[i + k] & masks[k]) != (vals[k] & masks[k])) { match = 0; break; }
    }
    if (match) ArrAppend(arr, ValInt((int64_t)i));
  }
  return arrv;
}

static const char *kR64[16] = {"rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi",
                               "r8","r9","r10","r11","r12","r13","r14","r15"};
static const char *kR32[16] = {"eax","ecx","edx","ebx","esp","ebp","esi","edi",
                               "r8d","r9d","r10d","r11d","r12d","r13d","r14d","r15d"};

static void FormatModRmMem(char *out, size_t cap, uint8_t mod, uint8_t rm, uint8_t rex_b,
                           uint8_t rex_x, const uint8_t *buf, size_t len, size_t *pos, uint64_t ip) {
  int r = (int)rm | (rex_b ? 8 : 0);
  if (mod == 3) { snprintf(out, cap, "%s", kR64[r]); return; }
  if (rm == 4 && *pos < len) {
    uint8_t sib = buf[(*pos)++];
    int base = (sib & 7) | (rex_b ? 8 : 0), idx = ((sib >> 3) & 7) | (rex_x ? 8 : 0);
    int sc = 1 << ((sib >> 6) & 3);
    if ((sib & 7) == 5 && mod == 0 && *pos + 4 <= len) {
      int32_t d = (int32_t)ReRd32(buf + *pos, 0); *pos += 4;
      snprintf(out, cap, "[%s*%d+0x%x]", idx == 4 ? "0" : kR64[idx], sc, (unsigned)d);
    } else if (mod == 1 && *pos < len) {
      int8_t d = (int8_t)buf[(*pos)++];
      if (idx == 4) snprintf(out, cap, "[%s%+d]", kR64[base], (int)d);
      else snprintf(out, cap, "[%s+%s*%d%+d]", kR64[base], kR64[idx], sc, (int)d);
    } else if (mod == 2 && *pos + 4 <= len) {
      int32_t d = (int32_t)ReRd32(buf + *pos, 0); *pos += 4;
      if (idx == 4) snprintf(out, cap, "[%s%+d]", kR64[base], (int)d);
      else snprintf(out, cap, "[%s+%s*%d%+d]", kR64[base], kR64[idx], sc, (int)d);
    } else {
      snprintf(out, cap, idx == 4 ? "[%s]" : "[%s+%s*%d]", kR64[base], kR64[idx], sc);
    }
    return;
  }
  if (mod == 0 && rm == 5 && *pos + 4 <= len) {
    int32_t d = (int32_t)ReRd32(buf + *pos, 0); *pos += 4;
    snprintf(out, cap, "[rip+0x%llx]", (unsigned long long)((int64_t)ip + (int64_t)*pos + d));
  } else if (mod == 1 && *pos < len) {
    int8_t d = (int8_t)buf[(*pos)++];
    snprintf(out, cap, "[%s%+d]", kR64[r], (int)d);
  } else if (mod == 2 && *pos + 4 <= len) {
    int32_t d = (int32_t)ReRd32(buf + *pos, 0); *pos += 4;
    snprintf(out, cap, "[%s%+d]", kR64[r], (int)d);
  } else {
    snprintf(out, cap, "[%s]", kR64[r]);
  }
}

static size_t DecodeX64One(const uint8_t *buf, size_t len, size_t off, uint64_t base,
                           char *mnem, size_t mcap, char *ops, size_t ocap) {
  if (off >= len) return 0;
  size_t p = off;
  uint8_t rex = 0; int p66 = 0;
  while (p < len && (buf[p] == 0x66 || buf[p] == 0x67 || (buf[p] >= 0x40 && buf[p] <= 0x4F))) {
    if (buf[p] == 0x66) p66 = 1;
    else if (buf[p] >= 0x40 && buf[p] <= 0x4F) rex = buf[p];
    p++;
  }
  if (p >= len) return 1;
  uint8_t rex_w = (rex >> 3) & 1, rex_r = (rex >> 2) & 1, rex_x = (rex >> 1) & 1, rex_b = rex & 1;
  uint8_t op = buf[p++];
  mnem[0] = '\0'; ops[0] = '\0';
  if (op == 0xC3) { snprintf(mnem, mcap, "ret"); return p - off; }
  if (op == 0x90) { snprintf(mnem, mcap, rex_b ? "xchg" : "nop"); if (rex_b) snprintf(ops, ocap, "r8, rax"); return p - off; }
  if (op == 0xCC) { snprintf(mnem, mcap, "int3"); return p - off; }
  if (op == 0xC9) { snprintf(mnem, mcap, "leave"); return p - off; }
  if (op == 0xF4) { snprintf(mnem, mcap, "hlt"); return p - off; }
  if (op == 0x0F && p < len) {
    uint8_t op2 = buf[p++];
    if (op2 == 0x05) { snprintf(mnem, mcap, "syscall"); return p - off; }
    if ((op2 >= 0x80 && op2 <= 0x8F) && p + 4 <= len) {
      int32_t rel = (int32_t)ReRd32(buf + p, 0); p += 4;
      snprintf(mnem, mcap, "jcc"); snprintf(ops, ocap, "0x%llx", (unsigned long long)(base + p + rel));
      return p - off;
    }
    snprintf(mnem, mcap, "db"); snprintf(ops, ocap, "0x0f, 0x%02x", (unsigned)op2);
    return p - off;
  }
  if (op >= 0x50 && op <= 0x57) { snprintf(mnem, mcap, "push"); snprintf(ops, ocap, "%s", kR64[(op - 0x50) | (rex_b << 3)]); return p - off; }
  if (op >= 0x58 && op <= 0x5F) { snprintf(mnem, mcap, "pop"); snprintf(ops, ocap, "%s", kR64[(op - 0x58) | (rex_b << 3)]); return p - off; }
  if (op >= 0xB8 && op <= 0xBF) {
    size_t isz = rex_w ? 8u : (p66 ? 2u : 4u);
    if (p + isz <= len) {
      uint64_t imm = (isz == 8) ? ReRd64(buf + p, 0) : (isz == 4 ? ReRd32(buf + p, 0) : ReRd16(buf + p, 0));
      p += isz;
      const char **rt = rex_w ? kR64 : kR32;
      snprintf(mnem, mcap, "mov");
      snprintf(ops, ocap, "%s, 0x%llx", rt[(op - 0xB8) | (rex_b << 3)], (unsigned long long)imm);
      return p - off;
    }
  }
  if (op == 0xE8 && p + 4 <= len) {
    int32_t rel = (int32_t)ReRd32(buf + p, 0); p += 4;
    snprintf(mnem, mcap, "call"); snprintf(ops, ocap, "0x%llx", (unsigned long long)(base + p + rel));
    return p - off;
  }
  if (op == 0xE9 && p + 4 <= len) {
    int32_t rel = (int32_t)ReRd32(buf + p, 0); p += 4;
    snprintf(mnem, mcap, "jmp"); snprintf(ops, ocap, "0x%llx", (unsigned long long)(base + p + rel));
    return p - off;
  }
  if ((op == 0xEB || (op >= 0x70 && op <= 0x7F)) && p < len) {
    int8_t rel = (int8_t)buf[p++];
    snprintf(mnem, mcap, op == 0xEB ? "jmp" : "jcc");
    snprintf(ops, ocap, "0x%llx", (unsigned long long)((int64_t)(base + p) + rel));
    return p - off;
  }
  if ((op == 0x89 || op == 0x8B || op == 0x31 || op == 0x33 || op == 0x01 || op == 0x29 || op == 0x39 || op == 0x85 || op == 0x8D) && p < len) {
    uint8_t mrm = buf[p++], mod = (mrm >> 6) & 3, reg = (mrm >> 3) & 7, rm = mrm & 7;
    const char *m = (op == 0x89 || op == 0x8B) ? "mov" : (op == 0x31 || op == 0x33 ? "xor" :
                    (op == 0x01 ? "add" : (op == 0x29 ? "sub" : (op == 0x39 ? "cmp" : (op == 0x85 ? "test" : "lea")))));
    snprintf(mnem, mcap, "%s", m);
    char lhs[48]; FormatModRmMem(lhs, sizeof(lhs), mod, rm, rex_b, rex_x, buf, len, &p, base);
    const char *rn = (rex_w || op == 0x8D) ? kR64[reg | (rex_r << 3)] : kR32[reg | (rex_r << 3)];
    if (op == 0x8B || op == 0x8D || op == 0x33) snprintf(ops, ocap, "%s, %s", rn, lhs);
    else snprintf(ops, ocap, "%s, %s", lhs, rn);
    return p - off;
  }
  if ((op == 0x81 || op == 0x83) && p < len) {
    uint8_t mrm = buf[p++], mod = (mrm >> 6) & 3, ext = (mrm >> 3) & 7, rm = mrm & 7;
    static const char *kAlu[8] = {"add","or","adc","sbb","and","sub","xor","cmp"};
    snprintf(mnem, mcap, "%s", kAlu[ext]);
    char lhs[48]; FormatModRmMem(lhs, sizeof(lhs), mod, rm, rex_b, rex_x, buf, len, &p, base);
    size_t isz = (op == 0x83) ? 1u : 4u;
    if (p + isz <= len) {
      int64_t imm = (op == 0x83) ? (int8_t)buf[p] : (int32_t)ReRd32(buf + p, 0);
      p += isz;
      snprintf(ops, ocap, "%s, 0x%llx", lhs, (unsigned long long)imm);
      return p - off;
    }
  }
  if (op == 0xFF && p < len) {
    uint8_t mrm = buf[p++], mod = (mrm >> 6) & 3, ext = (mrm >> 3) & 7, rm = mrm & 7;
    char dst[48]; FormatModRmMem(dst, sizeof(dst), mod, rm, rex_b, rex_x, buf, len, &p, base);
    snprintf(mnem, mcap, ext == 2 ? "call" : (ext == 4 ? "jmp" : (ext == 6 ? "push" : "op_ff")));
    snprintf(ops, ocap, "%s", dst);
    return p - off;
  }
  snprintf(mnem, mcap, "db"); snprintf(ops, ocap, "0x%02x", (unsigned)op);
  return p - off;
}

static void DecodeArm64One(uint32_t insn, uint64_t addr, char *mnem, size_t mcap, char *ops, size_t ocap) {
  mnem[0] = '\0'; ops[0] = '\0';
  if (insn == 0xD503201Fu) { snprintf(mnem, mcap, "nop"); return; }
  if (insn == 0xD65F03C0u) { snprintf(mnem, mcap, "ret"); return; }
  if ((insn & 0xFFFFFC1Fu) == 0xD65F0000u) { snprintf(mnem, mcap, "ret"); snprintf(ops, ocap, "x%u", (insn >> 5) & 31u); return; }
  if ((insn & 0xFFFFFC1Fu) == 0xD63F0000u) { snprintf(mnem, mcap, "blr"); snprintf(ops, ocap, "x%u", (insn >> 5) & 31u); return; }
  if ((insn & 0xFFFFFC1Fu) == 0xD61F0000u) { snprintf(mnem, mcap, "br"); snprintf(ops, ocap, "x%u", (insn >> 5) & 31u); return; }
  if ((insn & 0xFFE0001Fu) == 0xD4000001u) { snprintf(mnem, mcap, "svc"); snprintf(ops, ocap, "#0x%x", (insn >> 5) & 0xFFFFu); return; }
  if ((insn & 0xFFE0001Fu) == 0xD4200000u) { snprintf(mnem, mcap, "brk"); snprintf(ops, ocap, "#0x%x", (insn >> 5) & 0xFFFFu); return; }
  if ((insn & 0x7C000000u) == 0x14000000u) {
    int32_t imm26 = (int32_t)(insn << 6) >> 6;
    snprintf(mnem, mcap, (insn >> 31) ? "bl" : "b");
    snprintf(ops, ocap, "0x%llx", (unsigned long long)((int64_t)addr + (int64_t)imm26 * 4));
    return;
  }
  if ((insn & 0x7F800000u) == 0x52800000u) {
    int sf = (int)(insn >> 31), hw = (int)((insn >> 21) & 3u);
    uint32_t imm16 = (insn >> 5) & 0xFFFFu, rd = insn & 31u;
    snprintf(mnem, mcap, "movz"); snprintf(ops, ocap, "%c%u, #0x%x, lsl #%d", sf ? 'x' : 'w', rd, imm16, hw * 16);
    return;
  }
  if ((insn & 0x7F800000u) == 0x11000000u) {
    int sf = (int)(insn >> 31); uint32_t imm12 = (insn >> 10) & 0xFFFu, rn = (insn >> 5) & 31u, rd = insn & 31u;
    snprintf(mnem, mcap, (insn & 0x40000000u) ? "sub" : "add");
    snprintf(ops, ocap, "%c%u, %c%u, #0x%x", sf ? 'x' : 'w', rd, sf ? 'x' : 'w', rn, imm12);
    return;
  }
  if ((insn & 0xFFC00000u) == 0xA9400000u || (insn & 0xFFC00000u) == 0xA9000000u) {
    uint32_t rt = insn & 31u, rt2 = (insn >> 10) & 31u, rn = (insn >> 5) & 31u;
    int32_t imm7 = ((int32_t)(insn << 10) >> 25) * 8;
    snprintf(mnem, mcap, (insn & 0x00400000u) ? "ldp" : "stp");
    snprintf(ops, ocap, "x%u, x%u, [x%u, #%d]", rt, rt2, rn, imm7);
    return;
  }
  snprintf(mnem, mcap, ".word"); snprintf(ops, ocap, "0x%08x", insn);
}

static AKSValue DisasmBuffer(const uint8_t *buf, size_t len, const char *arch, uint64_t base) {
  AKSValue arrv = ValArr(16);
  AKSArray *arr = ValToArr(arrv);
  int is_arm64 = (arch && (strcmp(arch, "arm64") == 0 || strcmp(arch, "aarch64") == 0));
  if (is_arm64) {
    for (size_t off = 0; off + 4 <= len && arr->count < 1024; off += 4) {
      uint32_t insn = ReRd32(buf + off, 0);
      char mnem[24], ops[96], hex[16];
      DecodeArm64One(insn, base + off, mnem, sizeof(mnem), ops, sizeof(ops));
      snprintf(hex, sizeof(hex), "%02x%02x%02x%02x", buf[off], buf[off + 1], buf[off + 2], buf[off + 3]);
      AKSValue sv = ValStruct("AsmInsn");
      AKSStruct *s = ValToObj(sv);
      AksStructAppendField(s, "addr", ValInt((int64_t)(base + off)));
      AKSValue hx = ValStr(hex); AksStructAppendField(s, "bytes", hx);
      AKSValue mn = ValStr(mnem); AksStructAppendField(s, "mnemonic", mn);
      AKSValue op = ValStr(ops); AksStructAppendField(s, "op_str", op);
      ArrAppend(arr, sv);
    }
  } else {
    size_t off = 0;
    while (off < len && arr->count < 1024) {
      char mnem[24], ops[96], hex[40] = {0};
      size_t sz = DecodeX64One(buf, len, off, base, mnem, sizeof(mnem), ops, sizeof(ops));
      if (sz == 0) break;
      for (size_t k = 0; k < sz && k < 15; k++) snprintf(hex + k * 2, 3, "%02x", buf[off + k]);
      AKSValue sv = ValStruct("AsmInsn");
      AKSStruct *s = ValToObj(sv);
      AksStructAppendField(s, "addr", ValInt((int64_t)(base + off)));
      AKSValue hx = ValStr(hex); AksStructAppendField(s, "bytes", hx);
      AKSValue mn = ValStr(mnem); AksStructAppendField(s, "mnemonic", mn);
      AKSValue op = ValStr(ops); AksStructAppendField(s, "op_str", op);
      ArrAppend(arr, sv);
      off += sz;
    }
  }
  return arrv;
}

static AKSValue FindRopGadgets(const uint8_t *buf, size_t len, const char *arch, const char *filter) {
  AKSValue arrv = ValArr(16);
  AKSArray *arr = ValToArr(arrv);
  int is_arm64 = (arch && (strcmp(arch, "arm64") == 0 || strcmp(arch, "aarch64") == 0));
  if (is_arm64) {
    for (size_t off = 0; off + 4 <= len && arr->count < 512; off += 4) {
      uint32_t insn = ReRd32(buf + off, 0);
      if (insn != 0xD65F03C0u && (insn & 0xFFFFFC1Fu) != 0xD65F0000u) continue;
      for (int depth = 1; depth <= 3 && arr->count < 512; depth++) {
        size_t start = (off >= (size_t)depth * 4u) ? (off - (size_t)depth * 4u) : 0;
        char seq[256] = {0};
        for (size_t p = start; p <= off; p += 4) {
          char mn[24], op[96];
          DecodeArm64One(ReRd32(buf + p, 0), p, mn, sizeof(mn), op, sizeof(op));
          if (seq[0]) strncat(seq, " ; ", sizeof(seq) - strlen(seq) - 1);
          strncat(seq, mn, sizeof(seq) - strlen(seq) - 1);
          if (op[0]) { strncat(seq, " ", sizeof(seq) - strlen(seq) - 1); strncat(seq, op, sizeof(seq) - strlen(seq) - 1); }
        }
        if (filter && filter[0] && !strstr(seq, filter)) continue;
        AKSValue sv = ValStruct("RopGadget"); AKSStruct *s = ValToObj(sv);
        AksStructAppendField(s, "offset", ValInt((int64_t)start));
        AKSValue tx = ValStr(seq); AksStructAppendField(s, "text", tx);
        ArrAppend(arr, sv);
        if (start == 0) break;
      }
    }
  } else {
    for (size_t i = 0; i < len && arr->count < 512; i++) {
      int is_ret = (buf[i] == 0xC3);
      int is_sys = (i + 1 < len && buf[i] == 0x0F && buf[i + 1] == 0x05);
      if (!is_ret && !is_sys) continue;
      size_t end_off = i + (is_sys ? 2u : 1u);
      for (size_t back = 1; back <= 10 && back <= i && arr->count < 512; back++) {
        size_t start = i - back, p = start;
        char seq[256] = {0}; int valid = 1;
        while (p < end_off) {
          char mn[24], op[96];
          size_t sz = DecodeX64One(buf, end_off, p, 0, mn, sizeof(mn), op, sizeof(op));
          if (sz == 0 || strcmp(mn, "db") == 0) { valid = 0; break; }
          if (seq[0]) strncat(seq, " ; ", sizeof(seq) - strlen(seq) - 1);
          strncat(seq, mn, sizeof(seq) - strlen(seq) - 1);
          if (op[0]) { strncat(seq, " ", sizeof(seq) - strlen(seq) - 1); strncat(seq, op, sizeof(seq) - strlen(seq) - 1); }
          p += sz;
        }
        if (!valid || p != end_off) continue;
        if (filter && filter[0] && !strstr(seq, filter)) continue;
        AKSValue sv = ValStruct("RopGadget"); AKSStruct *s = ValToObj(sv);
        AksStructAppendField(s, "offset", ValInt((int64_t)start));
        AKSValue tx = ValStr(seq); AksStructAppendField(s, "text", tx);
        ArrAppend(arr, sv);
      }
    }
  }
  return arrv;
}

int ExecuteStdlibSecRe(VM *vm, VMTask *task, const char *name, int argc,
                       AKSValue **stacktopptr) {
  (void)vm; (void)task;

  if ((strcmp(name, "BinSections") == 0 || strcmp(name, "BinImports") == 0 ||
       strcmp(name, "BinExports") == 0) && argc == 1) {
    AKSValue v = POP();
    const uint8_t *ptr = NULL; size_t len = 0; uint8_t *own = NULL;
    if (!ReReadBytesArg(v, &ptr, &len, &own)) { ValFree(&v); return -1; }
    AKSValue res = (strcmp(name, "BinSections") == 0) ? ExtractSections(ptr, len)
                 : (strcmp(name, "BinImports") == 0) ? ExtractImports(ptr, len)
                                                     : ExtractExports(ptr, len);
    free(own); ValFree(&v);
    PUSH(res);
    return 1;
  }

  if (strcmp(name, "BinStrings") == 0 && (argc == 1 || argc == 2)) {
    int min_len = 4;
    if (argc == 2) { AKSValue mv = POP(); min_len = (int)ValToInt(mv); ValFree(&mv); }
    AKSValue v = POP();
    const uint8_t *ptr = NULL; size_t len = 0; uint8_t *own = NULL;
    if (!ReReadBytesArg(v, &ptr, &len, &own)) { ValFree(&v); return -1; }
    AKSValue res = ExtractStrings(ptr, len, min_len);
    free(own); ValFree(&v);
    PUSH(res);
    return 1;
  }

  if (strcmp(name, "BinYaraScan") == 0 && argc == 2) {
    AKSValue pv = POP(); AKSValue v = POP();
    const uint8_t *ptr = NULL; size_t len = 0; uint8_t *own = NULL;
    const char *pat = (ValKind(pv) == VALSTR && ValToStrPtr(pv)) ? ValToStrPtr(pv)->data : "";
    if (!ReReadBytesArg(v, &ptr, &len, &own)) { ValFree(&pv); ValFree(&v); return -1; }
    AKSValue res = YaraHexScan(ptr, len, pat);
    free(own); ValFree(&pv); ValFree(&v);
    PUSH(res);
    return 1;
  }

  if (strcmp(name, "BinDisasm") == 0 && (argc >= 1 && argc <= 3)) {
    uint64_t base = 0; const char *arch = "x86_64";
    AKSValue bval = ValNull(); int has_b = 0; AKSValue aval = ValNull(); int has_a = 0;
    if (argc == 3) { bval = POP(); has_b = 1; base = (uint64_t)ValToInt(bval); }
    if (argc >= 2) { aval = POP(); has_a = 1; if (ValKind(aval) == VALSTR && ValToStrPtr(aval)) arch = ValToStrPtr(aval)->data; }
    AKSValue v = POP();
    const uint8_t *ptr = NULL; size_t len = 0; uint8_t *own = NULL;
    int ok = ReReadBytesArg(v, &ptr, &len, &own);
    AKSValue res = ok ? DisasmBuffer(ptr, len, arch, base) : ValArr(0);
    free(own); ValFree(&v);
    if (has_a) ValFree(&aval);
    if (has_b) ValFree(&bval);
    if (!ok) return -1;
    PUSH(res);
    return 1;
  }

  if (strcmp(name, "BinFindGadgets") == 0 && (argc >= 1 && argc <= 3)) {
    const char *filter = ""; const char *arch = "x86_64";
    AKSValue fval = ValNull(); int has_f = 0; AKSValue aval = ValNull(); int has_a = 0;
    if (argc == 3) { fval = POP(); has_f = 1; if (ValKind(fval) == VALSTR && ValToStrPtr(fval)) filter = ValToStrPtr(fval)->data; }
    if (argc >= 2) { aval = POP(); has_a = 1; if (ValKind(aval) == VALSTR && ValToStrPtr(aval)) arch = ValToStrPtr(aval)->data; }
    AKSValue v = POP();
    const uint8_t *ptr = NULL; size_t len = 0; uint8_t *own = NULL;
    int ok = ReReadBytesArg(v, &ptr, &len, &own);
    AKSValue res = ok ? FindRopGadgets(ptr, len, arch, filter) : ValArr(0);
    free(own); ValFree(&v);
    if (has_a) ValFree(&aval);
    if (has_f) ValFree(&fval);
    if (!ok) return -1;
    PUSH(res);
    return 1;
  }

  if (strcmp(name, "BytesToStr") == 0 && argc == 1) {
    AKSValue v = POP();
    const uint8_t *ptr = NULL; size_t len = 0; uint8_t *own = NULL;
    if (!ReReadBytesArg(v, &ptr, &len, &own)) { ValFree(&v); return -1; }
    AKSValue s = ValStrLen((const char *)ptr, (int)len);
    free(own); ValFree(&v);
    PUSH(s);
    return 1;
  }

  if (strcmp(name, "StrToBytes") == 0 && argc == 1) {
    AKSValue v = POP();
    const uint8_t *ptr = NULL; size_t len = 0; uint8_t *own = NULL;
    if (!ReReadBytesArg(v, &ptr, &len, &own)) { ValFree(&v); return -1; }
    AKSValue arrv = ValArr((int)(len > 0 ? len : 1u));
    AKSArray *arr = ValToArr(arrv);
    for (size_t i = 0; i < len; i++) arr->items[i] = ValInt((int64_t)ptr[i]);
    arr->count = (int)len;
    free(own); ValFree(&v);
    PUSH(arrv);
    return 1;
  }

  if (strcmp(name, "ByteSlice") == 0 && argc == 3) {
    AKSValue lv = POP(); AKSValue ov = POP(); AKSValue v = POP();
    int64_t off = ValToInt(ov), slen = ValToInt(lv);
    ValFree(&lv); ValFree(&ov);
    const uint8_t *ptr = NULL; size_t len = 0; uint8_t *own = NULL;
    if (!ReReadBytesArg(v, &ptr, &len, &own)) { ValFree(&v); return -1; }
    if (off < 0) off = 0;
    size_t uoff = (size_t)off;
    size_t take = (uoff < len && slen > 0) ? (size_t)slen : 0u;
    if (uoff + take > len) take = len - uoff;
    AKSValue res = (ValKind(v) == VALARR) ? ValArr((int)(take > 0 ? take : 1u))
                                           : ValStrLen((const char *)(ptr + uoff), (int)take);
    if (ValKind(v) == VALARR) {
      AKSArray *arr = ValToArr(res);
      for (size_t i = 0; i < take; i++) arr->items[i] = ValInt((int64_t)ptr[uoff + i]);
      arr->count = (int)take;
    }
    free(own); ValFree(&v);
    PUSH(res);
    return 1;
  }

  return 0;
}
