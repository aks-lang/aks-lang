// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "sec_workbench.h"
#include "sec_re.h"
#include "sec_proto.h"
#include "cap_sandbox.h"
#include "crypto_internal.h"
#include "vm_stdlib.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint8_t g_aks_fuzz_cov_global[AKS_FUZZ_COV_SIZE] = {0};
uint8_t g_aks_fuzz_cov_run[AKS_FUZZ_COV_SIZE] = {0};
volatile int g_aks_fuzz_cov_active = 0;

void AksFuzzCovResetAll(void) {
  memset(g_aks_fuzz_cov_global, 0, sizeof(g_aks_fuzz_cov_global));
  memset(g_aks_fuzz_cov_run, 0, sizeof(g_aks_fuzz_cov_run));
}

void AksFuzzCovResetRun(void) {
  memset(g_aks_fuzz_cov_run, 0, sizeof(g_aks_fuzz_cov_run));
}

int AksFuzzCovMergeNew(uint32_t *out_total_edges) {
  int gained = 0;
  uint32_t total = 0;
  for (size_t i = 0; i < AKS_FUZZ_COV_SIZE; i++) {
    if (g_aks_fuzz_cov_run[i]) {
      if (!g_aks_fuzz_cov_global[i]) {
        g_aks_fuzz_cov_global[i] = 1;
        gained++;
      }
    }
    if (g_aks_fuzz_cov_global[i]) total++;
  }
  if (out_total_edges) *out_total_edges = total;
  return gained;
}

#define POP() (*--(*stacktopptr))
#define PUSH(v) do { *((*stacktopptr)++) = (v); } while (0)

static int SecReadBytesArg(AKSValue v, const uint8_t **out_ptr, size_t *out_len,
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

static size_t SecStrnlen(const char *s, size_t maxn) {
  size_t n = 0;
  while (s && n < maxn && s[n]) n++;
  return n;
}

static uint16_t RdU16(const uint8_t *p, int be) {
  return be ? (uint16_t)(((uint16_t)p[0] << 8) | p[1])
            : (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t RdU32(const uint8_t *p, int be) {
  return be ? (((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
               ((uint32_t)p[2] << 8) | p[3])
            : ((uint32_t)p[0] | ((uint32_t)p[1] << 8) |
               ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24));
}

static uint64_t RdU64(const uint8_t *p, int be) {
  uint64_t hi = RdU32(p, be), lo = RdU32(p + 4, be);
  return be ? ((hi << 32) | lo) : (hi | (lo << 32));
}

static void WrU16(uint8_t *p, uint16_t v, int be) {
  if (be) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
  else { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
}

static void WrU32(uint8_t *p, uint32_t v, int be) {
  if (be) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
  } else {
    p[0] = (uint8_t)v;         p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
  }
}

static void WrU64(uint8_t *p, uint64_t v, int be) {
  if (be) {
    WrU32(p, (uint32_t)(v >> 32), 1);
    WrU32(p + 4, (uint32_t)v, 1);
  } else {
    WrU32(p, (uint32_t)v, 0);
    WrU32(p + 4, (uint32_t)(v >> 32), 0);
  }
}

static double CalcShannonEntropy(const uint8_t *buf, size_t len) {
  if (!buf || len == 0) return 0.0;
  size_t freq[256] = {0};
  for (size_t i = 0; i < len; i++) freq[buf[i]]++;
  double ent = 0.0;
  double dlen = (double)len;
  for (int i = 0; i < 256; i++) {
    if (freq[i] == 0) continue;
    double p = (double)freq[i] / dlen;
    ent -= p * log2(p);
  }
  return ent;
}

static int BufContainsAscii(const uint8_t *buf, size_t len, const char *needle) {
  size_t nlen = strlen(needle);
  if (!buf || nlen == 0 || len < nlen) return 0;
  for (size_t i = 0; i + nlen <= len; i++) {
    if (buf[i] == (uint8_t)needle[0] && memcmp(buf + i, needle, nlen) == 0) {
      return 1;
    }
  }
  return 0;
}

/* Generates a cyclic De Bruijn sequence B(k, 4) over lowercase letters (period up to 26^4). */
static char *BuildCyclicPattern(size_t target_len) {
  const char alpha[] = "abcdefghijklmnopqrstuvwxyz";
  const int k = 26;
  const int n = 4;
  size_t cap = target_len > 0 ? target_len : 1u;
  char *out = (char *)malloc(cap + 1);
  if (!out) return NULL;
  if (target_len == 0) {
    out[0] = '\0';
    return out;
  }
  int *a = (int *)calloc((size_t)(k * n + 4), sizeof(int));
  if (!a) { free(out); return NULL; }
  /* Iterative De Bruijn FKM generation on small stack of frames */
  typedef struct { int t; int p; int j; int phase; } Frame;
  int max_depth = n + 2;
  Frame *st = (Frame *)calloc((size_t)max_depth, sizeof(Frame));
  if (!st) { free(a); free(out); return NULL; }

  size_t written = 0;
  int sp = 0;
  st[0].t = 1; st[0].p = 1; st[0].phase = 0;
  while (sp >= 0 && written < target_len) {
    Frame *f = &st[sp];
    if (f->phase == 0) {
      if (f->t > n) {
        if (n % f->p == 0) {
          for (int i = 1; i <= f->p && written < target_len; i++) {
            out[written++] = alpha[a[i]];
          }
        }
        sp--;
        continue;
      }
      a[f->t] = a[f->t - f->p];
      f->phase = 1;
      sp++;
      st[sp].t = f->t + 1; st[sp].p = f->p; st[sp].phase = 0;
    } else if (f->phase == 1) {
      f->j = a[f->t - f->p] + 1;
      f->phase = 2;
    } else {
      if (f->j < k) {
        a[f->t] = f->j++;
        sp++;
        st[sp].t = f->t + 1; st[sp].p = f->t; st[sp].phase = 0;
      } else {
        sp--;
      }
    }
  }
  free(st);
  free(a);
  while (written < target_len) {
    out[written] = out[written % (written > 0 ? written : 1)];
    written++;
  }
  out[target_len] = '\0';
  return out;
}

static void SetStructStr(AKSStruct *s, const char *k, const char *v) {
  AKSValue val = ValStr(v ? v : "");
  if (!AksStructAppendField(s, k, val)) ValFree(&val);
}

static void SetStructInt(AKSStruct *s, const char *k, int64_t v) {
  AksStructAppendField(s, k, ValInt(v));
}

static void SetStructBool(AKSStruct *s, const char *k, int b) {
  AksStructAppendField(s, k, ValBool(b ? 1 : 0));
}

static void SetStructFloat(AKSStruct *s, const char *k, double d) {
  AksStructAppendField(s, k, ValFloat(d));
}

static const char *ElfMachineName(uint16_t em) {
  switch (em) {
    case 3:   return "x86";
    case 40:  return "arm";
    case 62:  return "x86_64";
    case 183: return "aarch64";
    case 243: return "riscv";
    default:  return "unknown";
  }
}

static const char *PeMachineName(uint16_t m) {
  switch (m) {
    case 0x014c: return "x86";
    case 0x8664: return "x86_64";
    case 0xAA64: return "aarch64";
    case 0x01c4: return "arm";
    default:     return "unknown";
  }
}

static AKSValue InspectBinaryBuffer(const uint8_t *buf, size_t len) {
  AKSValue sv = ValStruct("BinInfo");
  AKSStruct *s = ValToObj(sv);
  const char *fmt = "UNKNOWN";
  int bits = 0;
  const char *endian = "little";
  const char *arch = "unknown";
  const char *btype = "UNKNOWN";
  int64_t entry = 0;
  int nx = 0, pie = 0, is_signed = 0;
  const char *relro = "none";
  int canary = BufContainsAscii(buf, len, "__stack_chk_fail") ||
               BufContainsAscii(buf, len, "__security_cookie");
  AKSValue sec_arr = ValArr(8);
  AKSArray *sa = ValToArr(sec_arr);

  if (len >= 52 && buf[0] == 0x7Fu && buf[1] == 'E' && buf[2] == 'L' && buf[3] == 'F') {
    fmt = "ELF";
    int cls = buf[4];
    int be = (buf[5] == 2);
    bits = (cls == 2) ? 64 : (cls == 1 ? 32 : 0);
    endian = be ? "big" : "little";
    uint16_t e_type = RdU16(buf + 16, be);
    uint16_t e_mach = RdU16(buf + 18, be);
    arch = ElfMachineName(e_mach);
    btype = (e_type == 2) ? "EXEC" : (e_type == 3 ? "DYN" : (e_type == 1 ? "REL" : "UNKNOWN"));
    pie = (e_type == 3);
    if (cls == 2 && len >= 64) {
      entry = (int64_t)(RdU64(buf + 24, be) & 0x00007FFFFFFFFFFFULL);
      uint64_t phoff = RdU64(buf + 32, be);
      uint64_t shoff = RdU64(buf + 40, be);
      uint16_t phentsize = RdU16(buf + 54, be);
      uint16_t phnum = RdU16(buf + 56, be);
      uint16_t shentsize = RdU16(buf + 58, be);
      uint16_t shnum = RdU16(buf + 60, be);
      uint16_t shstrndx = RdU16(buf + 62, be);
      int has_relro = 0, has_bind_now = 0;
      for (uint16_t i = 0; i < phnum && phentsize >= 56; i++) {
        uint64_t off = phoff + (uint64_t)i * phentsize;
        if (off + 56 > len) break;
        uint32_t pt = RdU32(buf + off, be);
        uint32_t pf = RdU32(buf + off + 4, be);
        if (pt == 0x6474e551u && !(pf & 1u)) nx = 1; /* PT_GNU_STACK */
        if (pt == 0x6474e552u) has_relro = 1;         /* PT_GNU_RELRO */
        if (pt == 2u) { /* PT_DYNAMIC */
          uint64_t doff = RdU64(buf + off + 8, be);
          uint64_t dsz = RdU64(buf + off + 32, be);
          for (uint64_t j = 0; j + 16 <= dsz && doff + j + 16 <= len; j += 16) {
            int64_t tag = (int64_t)RdU64(buf + doff + j, be);
            uint64_t dval = RdU64(buf + doff + j + 8, be);
            if (tag == 0) break;
            if (tag == 24 || (tag == 30 && (dval & 8u)) || (tag == 0x6ffffffbu && (dval & 1u))) {
              has_bind_now = 1;
            }
          }
        }
      }
      if (has_relro) relro = has_bind_now ? "full" : "partial";
      if (shnum > 0 && shentsize >= 64 && shstrndx < shnum) {
        uint64_t strhdr = shoff + (uint64_t)shstrndx * shentsize;
        if (strhdr + 64 <= len) {
          uint64_t stroff = RdU64(buf + strhdr + 24, be);
          uint64_t strsz = RdU64(buf + strhdr + 32, be);
          for (uint16_t i = 0; i < shnum && sa->count < 64; i++) {
            uint64_t sh = shoff + (uint64_t)i * shentsize;
            if (sh + 64 > len) break;
            uint32_t noff = RdU32(buf + sh, be);
            if ((uint64_t)noff < strsz && stroff + noff < len) {
              const char *sn = (const char *)(buf + stroff + noff);
              size_t maxc = len - (size_t)(stroff + noff);
              size_t sl = SecStrnlen(sn, maxc < 63 ? maxc : 63);
              if (sl > 0) {
                if (sa->count >= sa->capacity) AksArrayEnsureCapacity(sa, sa->count + 1);
                sa->items[sa->count++] = ValStrLen(sn, (int)sl);
              }
            }
          }
        }
      }
    } else if (cls == 1 && len >= 52) {
      entry = (int64_t)RdU32(buf + 24, be);
      uint32_t phoff = RdU32(buf + 28, be);
      uint16_t phentsize = RdU16(buf + 42, be);
      uint16_t phnum = RdU16(buf + 44, be);
      int has_relro = 0;
      for (uint16_t i = 0; i < phnum && phentsize >= 32; i++) {
        uint64_t off = (uint64_t)phoff + (uint64_t)i * phentsize;
        if (off + 32 > len) break;
        uint32_t pt = RdU32(buf + off, be);
        uint32_t pf = RdU32(buf + off + 24, be);
        if (pt == 0x6474e551u && !(pf & 1u)) nx = 1;
        if (pt == 0x6474e552u) has_relro = 1;
      }
      if (has_relro) relro = "partial";
    }
  } else if (len >= 64 && buf[0] == 'M' && buf[1] == 'Z') {
    uint32_t pe_off = RdU32(buf + 60, 0);
    if ((uint64_t)pe_off + 24 <= len && memcmp(buf + pe_off, "PE\0\0", 4) == 0) {
      fmt = "PE";
      const uint8_t *fh = buf + pe_off + 4;
      uint16_t mach = RdU16(fh, 0);
      uint16_t nsec = RdU16(fh + 2, 0);
      uint16_t optsz = RdU16(fh + 16, 0);
      uint16_t chars = RdU16(fh + 18, 0);
      arch = PeMachineName(mach);
      btype = (chars & 0x2000u) ? "DLL" : "EXEC";
      const uint8_t *opt = fh + 20;
      if ((size_t)(opt - buf) + optsz <= len && optsz >= 24) {
        uint16_t omagic = RdU16(opt, 0);
        entry = (int64_t)RdU32(opt + 16, 0);
        if (omagic == 0x020bu && optsz >= 112) {
          bits = 64;
          uint16_t dllchars = RdU16(opt + 70, 0);
          pie = (dllchars & 0x0040u) != 0;
          nx = (dllchars & 0x0100u) != 0;
          uint32_t n_rva = RdU32(opt + 108, 0);
          if (n_rva > 4 && optsz >= 112 + 5 * 8) {
            is_signed = RdU32(opt + 112 + 4 * 8 + 4, 0) > 0;
          }
        } else if (omagic == 0x010bu && optsz >= 96) {
          bits = 32;
          uint16_t dllchars = RdU16(opt + 70, 0);
          pie = (dllchars & 0x0040u) != 0;
          nx = (dllchars & 0x0100u) != 0;
          uint32_t n_rva = RdU32(opt + 92, 0);
          if (n_rva > 4 && optsz >= 96 + 5 * 8) {
            is_signed = RdU32(opt + 96 + 4 * 8 + 4, 0) > 0;
          }
        }
      }
      const uint8_t *secs = opt + optsz;
      for (uint16_t i = 0; i < nsec && sa->count < 64; i++) {
        const uint8_t *sh = secs + (size_t)i * 40;
        if ((size_t)(sh + 40 - buf) > len) break;
        size_t sl = SecStrnlen((const char *)sh, 8);
        if (sl > 0) {
          if (sa->count >= sa->capacity) AksArrayEnsureCapacity(sa, sa->count + 1);
          sa->items[sa->count++] = ValStrLen((const char *)sh, (int)sl);
        }
      }
    }
  } else if (len >= 32) {
    uint32_t m_le = RdU32(buf, 0);
    if (m_le == 0xFEEDFACFu || m_le == 0xFEEDFACEu || m_le == 0xCFFAEDFEu || m_le == 0xCEFAEDFEu) {
      fmt = "Mach-O";
      int be = (buf[0] == 0xFE && buf[1] == 0xED);
      bits = (m_le == 0xFEEDFACFu || m_le == 0xCFFAEDFEu) ? 64 : 32;
      endian = be ? "big" : "little";
      uint32_t cputype = RdU32(buf + 4, be);
      uint32_t filetype = RdU32(buf + 12, be);
      uint32_t ncmds = RdU32(buf + 16, be);
      uint32_t mflags = RdU32(buf + 24, be);
      arch = ((cputype & 0xFFu) == 7u) ? (bits == 64 ? "x86_64" : "x86")
             : (((cputype & 0xFFu) == 12u) ? (bits == 64 ? "aarch64" : "arm") : "unknown");
      btype = (filetype == 2u) ? "EXEC" : ((filetype == 6u) ? "DYLIB" : "OBJ");
      pie = (mflags & 0x200000u) != 0;
      nx = (mflags & 0x1000000u) != 0 || bits == 64;
      size_t off = (bits == 64) ? 32u : 28u;
      for (uint32_t i = 0; i < ncmds && off + 8 <= len; i++) {
        uint32_t cmd = RdU32(buf + off, be);
        uint32_t cmdsz = RdU32(buf + off + 4, be);
        if (cmdsz < 8 || off + cmdsz > len) break;
        if (cmd == 0x1du) is_signed = 1; /* LC_CODE_SIGNATURE */
        if ((cmd == 0x19u || cmd == 0x01u) && cmdsz >= 24) {
          size_t sl = SecStrnlen((const char *)(buf + off + 8), 16);
          if (sl > 0 && sa->count < 64) {
            if (sa->count >= sa->capacity) AksArrayEnsureCapacity(sa, sa->count + 1);
            sa->items[sa->count++] = ValStrLen((const char *)(buf + off + 8), (int)sl);
          }
        }
        off += cmdsz;
      }
    }
  }

  SetStructStr(s, "format", fmt);
  SetStructInt(s, "bits", bits);
  SetStructStr(s, "endian", endian);
  SetStructStr(s, "arch", arch);
  SetStructStr(s, "type", btype);
  SetStructInt(s, "entry", entry);
  SetStructBool(s, "nx", nx);
  SetStructBool(s, "pie", pie);
  SetStructStr(s, "relro", relro);
  SetStructBool(s, "canary", canary);
  SetStructBool(s, "signed", is_signed);
  SetStructInt(s, "section_count", sa->count);
  if (!AksStructAppendField(s, "sections", sec_arr)) ValFree(&sec_arr);
  SetStructFloat(s, "entropy", CalcShannonEntropy(buf, len));
  return sv;
}

static void FmtIPv4(const uint8_t *p, char *out, size_t cap) {
  snprintf(out, cap, "%u.%u.%u.%u", p[0], p[1], p[2], p[3]);
}

static void FmtIPv6(const uint8_t *p, char *out, size_t cap) {
  snprintf(out, cap, "%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x",
           p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7],
           p[8], p[9], p[10], p[11], p[12], p[13], p[14], p[15]);
}

static AKSValue ParsePcapBuffer(const uint8_t *buf, size_t len) {
  AKSValue arr = ValArr(16);
  AKSArray *pa = ValToArr(arr);
  if (!buf || len < 24) return arr;
  uint32_t magic_le = RdU32(buf, 0);
  int be = 0;
  if (magic_le == 0xa1b2c3d4u || magic_le == 0xa1b23c4du) be = 0;
  else if (magic_le == 0xd4c3b2a1u || magic_le == 0x4d3cb2a1u) be = 1;
  else return arr;

  uint32_t linktype = RdU32(buf + 20, be);
  size_t off = 24;
  while (off + 16 <= len && pa->count < 65536) {
    uint32_t ts_sec = RdU32(buf + off, be);
    uint32_t ts_usec = RdU32(buf + off + 4, be);
    uint32_t incl_len = RdU32(buf + off + 8, be);
    uint32_t orig_len = RdU32(buf + off + 12, be);
    off += 16;
    if (incl_len > len - off) break;
    const uint8_t *pkt = buf + off;
    off += incl_len;

    AKSValue pv = ValStruct("PcapPacket");
    AKSStruct *ps = ValToObj(pv);
    uint16_t eth_type = 0;
    int ip_proto = 0, src_port = 0, dst_port = 0, tcp_flags = 0;
    char src_ip[64] = {0}, dst_ip[64] = {0};
    size_t l3_off = 0, pay_off = 0;

    if (linktype == 1u && incl_len >= 14) {
      eth_type = RdU16(pkt + 12, 1);
      l3_off = 14;
      if (eth_type == 0x8100u && incl_len >= 18) {
        eth_type = RdU16(pkt + 16, 1);
        l3_off = 18;
      }
      pay_off = l3_off;
    } else if (linktype == 101u && incl_len >= 1) {
      int ver = (pkt[0] >> 4) & 0xF;
      eth_type = (ver == 6) ? 0x86DDu : 0x0800u;
    }

    size_t l4_off = l3_off;
    if (eth_type == 0x0800u && l3_off + 20 <= incl_len) {
      size_t ihl = (size_t)(pkt[l3_off] & 0x0Fu) * 4u;
      if (ihl >= 20 && l3_off + ihl <= incl_len) {
        ip_proto = pkt[l3_off + 9];
        FmtIPv4(pkt + l3_off + 12, src_ip, sizeof(src_ip));
        FmtIPv4(pkt + l3_off + 16, dst_ip, sizeof(dst_ip));
        l4_off = l3_off + ihl;
        pay_off = l4_off;
      }
    } else if (eth_type == 0x86DDu && l3_off + 40 <= incl_len) {
      ip_proto = pkt[l3_off + 6];
      FmtIPv6(pkt + l3_off + 8, src_ip, sizeof(src_ip));
      FmtIPv6(pkt + l3_off + 24, dst_ip, sizeof(dst_ip));
      l4_off = l3_off + 40;
      pay_off = l4_off;
    }

    if (ip_proto == 6 && l4_off + 20 <= incl_len) {
      src_port = RdU16(pkt + l4_off, 1);
      dst_port = RdU16(pkt + l4_off + 2, 1);
      size_t doff = (size_t)((pkt[l4_off + 12] >> 4) & 0x0Fu) * 4u;
      tcp_flags = pkt[l4_off + 13];
      pay_off = (doff >= 20 && l4_off + doff <= incl_len) ? (l4_off + doff) : (l4_off + 20);
    } else if (ip_proto == 17 && l4_off + 8 <= incl_len) {
      src_port = RdU16(pkt + l4_off, 1);
      dst_port = RdU16(pkt + l4_off + 2, 1);
      pay_off = l4_off + 8;
    }

    size_t plen = (pay_off <= incl_len) ? (incl_len - pay_off) : 0;
    SetStructInt(ps, "ts_sec", (int64_t)ts_sec);
    SetStructInt(ps, "ts_usec", (int64_t)ts_usec);
    SetStructInt(ps, "orig_len", (int64_t)orig_len);
    SetStructInt(ps, "incl_len", (int64_t)incl_len);
    SetStructInt(ps, "eth_type", (int64_t)eth_type);
    SetStructInt(ps, "ip_proto", (int64_t)ip_proto);
    SetStructStr(ps, "src_ip", src_ip);
    SetStructStr(ps, "dst_ip", dst_ip);
    SetStructInt(ps, "src_port", (int64_t)src_port);
    SetStructInt(ps, "dst_port", (int64_t)dst_port);
    SetStructInt(ps, "tcp_flags", (int64_t)tcp_flags);
    AKSValue pbytes = ValStrLen(plen > 0 ? (const char *)(pkt + pay_off) : "", (int)plen);
    if (!AksStructAppendField(ps, "payload", pbytes)) ValFree(&pbytes);
    AKSValue rawv = ValStrLen((const char *)pkt, (int)incl_len);
    if (!AksStructAppendField(ps, "raw", rawv)) ValFree(&rawv);

    if (pa->count >= pa->capacity) AksArrayEnsureCapacity(pa, pa->count + 1);
    pa->items[pa->count++] = pv;
  }
  return arr;
}

static uint8_t *SecReadFileBytes(const char *path, size_t *out_len) {
  *out_len = 0;
  FILE *f = fopen(path, "rb");
  if (!f) return NULL;
  if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
  long sz = ftell(f);
  if (sz < 0 || (uint64_t)sz > 64u * 1024u * 1024u || fseek(f, 0, SEEK_SET) != 0) {
    fclose(f);
    return NULL;
  }
  uint8_t *buf = (uint8_t *)malloc(sz > 0 ? (size_t)sz : 1u);
  if (!buf) { fclose(f); return NULL; }
  size_t nr = (sz > 0) ? fread(buf, 1, (size_t)sz, f) : 0;
  fclose(f);
  if (nr != (size_t)sz) { free(buf); return NULL; }
  *out_len = nr;
  return buf;
}

static int AsnReadTlv(const uint8_t *buf, size_t end, size_t *pos,
                      uint8_t *tag, size_t *val_off, size_t *val_len) {
  if (*pos >= end) return 0;
  *tag = buf[(*pos)++];
  if (*pos >= end) return 0;
  uint8_t lb = buf[(*pos)++];
  size_t len = 0;
  if ((lb & 0x80u) == 0) {
    len = lb;
  } else {
    int nbytes = lb & 0x7Fu;
    if (nbytes == 0 || nbytes > 4 || *pos + (size_t)nbytes > end) return 0;
    for (int i = 0; i < nbytes; i++) len = (len << 8) | buf[(*pos)++];
  }
  if (len > end - *pos) return 0;
  *val_off = *pos;
  *val_len = len;
  *pos += len;
  return 1;
}

static void AsnFormatDn(const uint8_t *buf, size_t off, size_t len,
                        char *out, size_t cap) {
  out[0] = '\0';
  size_t pos = off, end = off + len, used = 0;
  uint8_t tag = 0;
  size_t r_off = 0, r_len = 0;
  while (AsnReadTlv(buf, end, &pos, &tag, &r_off, &r_len)) {
    if (tag != 0x31u) continue; /* SET */
    size_t sp = r_off, send = r_off + r_len;
    uint8_t st = 0;
    size_t q_off = 0, q_len = 0;
    while (AsnReadTlv(buf, send, &sp, &st, &q_off, &q_len)) {
      if (st != 0x30u) continue; /* SEQUENCE */
      size_t qp = q_off, qend = q_off + q_len;
      uint8_t ot = 0, vt = 0;
      size_t o_off = 0, o_len = 0, v_off = 0, v_len = 0;
      if (!AsnReadTlv(buf, qend, &qp, &ot, &o_off, &o_len) || ot != 0x06u) continue;
      if (!AsnReadTlv(buf, qend, &qp, &vt, &v_off, &v_len)) continue;
      const char *kname = NULL;
      if (o_len == 3 && buf[o_off] == 0x55 && buf[o_off + 1] == 0x04) {
        if (buf[o_off + 2] == 3) kname = "CN";
        else if (buf[o_off + 2] == 10) kname = "O";
        else if (buf[o_off + 2] == 6) kname = "C";
      }
      if (kname && v_len > 0 && used + 16 < cap) {
        int n = snprintf(out + used, cap - used, "%s%s=%.*s",
                         used > 0 ? ", " : "", kname,
                         (int)(v_len < 96 ? v_len : 96), (const char *)(buf + v_off));
        if (n > 0) used += (size_t)n;
      }
    }
  }
}

static AKSValue ParseX509Buffer(const uint8_t *buf, size_t len) {
  AKSValue sv = ValStruct("X509Info");
  AKSStruct *s = ValToObj(sv);
  char serial[128] = {0}, issuer[256] = {0}, subject[256] = {0};
  char not_before[64] = {0}, not_after[64] = {0}, san[256] = {0};
  int valid_der = 0;

  size_t pos = 0;
  uint8_t tag = 0;
  size_t c_off = 0, c_len = 0;
  if (AsnReadTlv(buf, len, &pos, &tag, &c_off, &c_len) && tag == 0x30u) {
    size_t tp = c_off, tend = c_off + c_len;
    size_t tbs_off = 0, tbs_len = 0;
    if (AsnReadTlv(buf, tend, &tp, &tag, &tbs_off, &tbs_len) && tag == 0x30u) {
      valid_der = 1;
      size_t p = tbs_off, e = tbs_off + tbs_len;
      size_t f_off = 0, f_len = 0;
      if (AsnReadTlv(buf, e, &p, &tag, &f_off, &f_len) && tag == 0xA0u) {
        /* optional [0] version */
        if (!AsnReadTlv(buf, e, &p, &tag, &f_off, &f_len)) f_len = 0;
      }
      if (tag == 0x02u && f_len > 0) {
        size_t sl = f_len < 32 ? f_len : 32;
        HexEncodeC(buf + f_off, sl, serial);
      }
      AsnReadTlv(buf, e, &p, &tag, &f_off, &f_len); /* signature alg */
      if (AsnReadTlv(buf, e, &p, &tag, &f_off, &f_len) && tag == 0x30u) {
        AsnFormatDn(buf, f_off, f_len, issuer, sizeof(issuer));
      }
      if (AsnReadTlv(buf, e, &p, &tag, &f_off, &f_len) && tag == 0x30u) {
        size_t vp = f_off, vend = f_off + f_len;
        size_t t1o = 0, t1l = 0, t2o = 0, t2l = 0;
        if (AsnReadTlv(buf, vend, &vp, &tag, &t1o, &t1l)) {
          snprintf(not_before, sizeof(not_before), "%.*s",
                   (int)(t1l < 40 ? t1l : 40), (const char *)(buf + t1o));
        }
        if (AsnReadTlv(buf, vend, &vp, &tag, &t2o, &t2l)) {
          snprintf(not_after, sizeof(not_after), "%.*s",
                   (int)(t2l < 40 ? t2l : 40), (const char *)(buf + t2o));
        }
      }
      if (AsnReadTlv(buf, e, &p, &tag, &f_off, &f_len) && tag == 0x30u) {
        AsnFormatDn(buf, f_off, f_len, subject, sizeof(subject));
      }
      /* Scan remaining TBS bytes for SAN extension OID 2.5.29.17 (55 1d 11) */
      for (size_t i = p; i + 6 < e; i++) {
        if (buf[i] == 0x06 && buf[i + 1] == 0x03 && buf[i + 2] == 0x55 &&
            buf[i + 3] == 0x1D && buf[i + 4] == 0x11) {
          size_t ep = i + 5, o_off = 0, o_len = 0;
          uint8_t ot = 0;
          if (AsnReadTlv(buf, e, &ep, &ot, &o_off, &o_len) && ot == 0x04u) {
            size_t sp2 = o_off, send2 = o_off + o_len, s_off = 0, s_len = 0;
            uint8_t st2 = 0;
            if (AsnReadTlv(buf, send2, &sp2, &st2, &s_off, &s_len) && st2 == 0x30u) {
              size_t gpos = s_off, gend = s_off + s_len, used = 0;
              while (AsnReadTlv(buf, gend, &gpos, &st2, &s_off, &s_len)) {
                if (st2 == 0x82u && used + 8 < sizeof(san)) {
                  int n = snprintf(san + used, sizeof(san) - used, "%s%.*s",
                                   used > 0 ? "," : "",
                                   (int)(s_len < 96 ? s_len : 96),
                                   (const char *)(buf + s_off));
                  if (n > 0) used += (size_t)n;
                }
              }
            }
          }
          break;
        }
      }
    }
  }
  SetStructBool(s, "valid", valid_der);
  SetStructStr(s, "serial_hex", serial);
  SetStructStr(s, "issuer", issuer);
  SetStructStr(s, "subject", subject);
  SetStructStr(s, "not_before", not_before);
  SetStructStr(s, "not_after", not_after);
  SetStructStr(s, "san", san);
  return sv;
}

static char *B64UrlToStd(const char *b64u, size_t len) {
  size_t pad = (4u - (len % 4u)) % 4u;
  char *out = (char *)malloc(len + pad + 1);
  if (!out) return NULL;
  for (size_t i = 0; i < len; i++) {
    char c = b64u[i];
    out[i] = (c == '-') ? '+' : ((c == '_') ? '/' : c);
  }
  for (size_t i = 0; i < pad; i++) out[len + i] = '=';
  out[len + pad] = '\0';
  return out;
}

static int SplitJwtToken(const char *tok, const char **p1, size_t *l1,
                         const char **p2, size_t *l2, const char **p3, size_t *l3) {
  if (!tok) return 0;
  const char *d1 = strchr(tok, '.');
  if (!d1) return 0;
  const char *d2 = strchr(d1 + 1, '.');
  if (!d2 || strchr(d2 + 1, '.') != NULL) return 0;
  *p1 = tok; *l1 = (size_t)(d1 - tok);
  *p2 = d1 + 1; *l2 = (size_t)(d2 - (d1 + 1));
  *p3 = d2 + 1; *l3 = strlen(d2 + 1);
  return (*l1 > 0 && *l2 > 0);
}

AKSValue AksSecParseX509Buffer(const uint8_t *buf, size_t len) {
  return ParseX509Buffer(buf, len);
}

int ExecuteStdlibSecWorkbench(VM *vm, VMTask *task, const char *name, int argc,
                              AKSValue **stacktopptr) {
  (void)vm;
  (void)task;
  if (!name) return 0;

  if ((strcmp(name, "PackU16LE") == 0 || strcmp(name, "PackU16BE") == 0 ||
       strcmp(name, "PackU32LE") == 0 || strcmp(name, "PackU32BE") == 0 ||
       strcmp(name, "PackU64LE") == 0 || strcmp(name, "PackU64BE") == 0) && argc == 1) {
    AKSValue v = POP();
    uint64_t uv = (uint64_t)ValToInt(v);
    ValFree(&v);
    int be = (strstr(name, "BE") != NULL);
    uint8_t buf[8];
    int sz = 4;
    if (strstr(name, "16")) { WrU16(buf, (uint16_t)uv, be); sz = 2; }
    else if (strstr(name, "64")) { WrU64(buf, uv, be); sz = 8; }
    else { WrU32(buf, (uint32_t)uv, be); sz = 4; }
    PUSH(ValStrLen((const char *)buf, sz));
    return 1;
  }

  if ((strcmp(name, "UnpackU16LE") == 0 || strcmp(name, "UnpackU16BE") == 0 ||
       strcmp(name, "UnpackU32LE") == 0 || strcmp(name, "UnpackU32BE") == 0 ||
       strcmp(name, "UnpackU64LE") == 0 || strcmp(name, "UnpackU64BE") == 0) &&
      (argc == 1 || argc == 2)) {
    AKSValue off_v = (argc == 2) ? POP() : ValInt(0);
    AKSValue data_v = POP();
    int64_t off = ValToInt(off_v);
    const uint8_t *ptr = NULL;
    size_t len = 0;
    uint8_t *owned = NULL;
    if (!SecReadBytesArg(data_v, &ptr, &len, &owned)) {
      ValFree(&off_v); ValFree(&data_v);
      return -1;
    }
    int be = (strstr(name, "BE") != NULL);
    size_t need = strstr(name, "16") ? 2u : (strstr(name, "64") ? 8u : 4u);
    if (off < 0 || (size_t)off > len || need > len - (size_t)off) {
      free(owned); ValFree(&off_v); ValFree(&data_v);
      PUSH(ValInt(-1));
      return 1;
    }
    int64_t res = 0;
    if (need == 2) res = (int64_t)RdU16(ptr + off, be);
    else if (need == 4) res = (int64_t)RdU32(ptr + off, be);
    else res = (int64_t)(RdU64(ptr + off, be) & 0x00007FFFFFFFFFFFULL);
    free(owned); ValFree(&off_v); ValFree(&data_v);
    PUSH(ValInt(res));
    return 1;
  }

  if (strcmp(name, "HexEncodeBytes") == 0 && argc == 1) {
    AKSValue v = POP();
    const uint8_t *ptr = NULL; size_t len = 0; uint8_t *owned = NULL;
    if (!SecReadBytesArg(v, &ptr, &len, &owned)) { ValFree(&v); return -1; }
    char *hx = (char *)malloc(len * 2u + 1u);
    if (!hx) { free(owned); ValFree(&v); return -1; }
    HexEncodeC(ptr, len, hx);
    AKSValue sv = ValStrLen(hx, (int)(len * 2u));
    free(hx); free(owned); ValFree(&v);
    PUSH(sv);
    return 1;
  }

  if (strcmp(name, "HexDecodeBytes") == 0 && argc == 1) {
    AKSValue v = POP();
    if (ValKind(v) != VALSTR || !ValToStrPtr(v)) { ValFree(&v); return -1; }
    const char *s = ValToStrPtr(v)->data;
    size_t slen = (size_t)ValToStrPtr(v)->len;
    if ((slen & 1u) != 0) { ValFree(&v); PUSH(ValNull()); return 1; }
    uint8_t *out = (uint8_t *)malloc(slen / 2u + 1u);
    if (!out) { ValFree(&v); return -1; }
    if (!AksParseHexBytes(s, out, slen / 2u)) {
      free(out); ValFree(&v); PUSH(ValNull()); return 1;
    }
    AKSValue res = ValStrLen((const char *)out, (int)(slen / 2u));
    free(out); ValFree(&v);
    PUSH(res);
    return 1;
  }

  if (strcmp(name, "XorBytes") == 0 && argc == 2) {
    AKSValue kv = POP(); AKSValue dv = POP();
    const uint8_t *dptr = NULL, *kptr = NULL;
    size_t dlen = 0, klen = 0;
    uint8_t *down = NULL, *kown = NULL;
    if (!SecReadBytesArg(dv, &dptr, &dlen, &down) ||
        !SecReadBytesArg(kv, &kptr, &klen, &kown) || klen == 0) {
      free(down); free(kown); ValFree(&kv); ValFree(&dv);
      return -1;
    }
    uint8_t *out = (uint8_t *)malloc(dlen > 0 ? dlen : 1u);
    if (!out) { free(down); free(kown); ValFree(&kv); ValFree(&dv); return -1; }
    for (size_t i = 0; i < dlen; i++) out[i] = (uint8_t)(dptr[i] ^ kptr[i % klen]);
    AKSValue res = ValStrLen((const char *)out, (int)dlen);
    free(out); free(down); free(kown); ValFree(&kv); ValFree(&dv);
    PUSH(res);
    return 1;
  }

  if (strcmp(name, "HexdumpBytes") == 0 && (argc == 1 || argc == 2)) {
    AKSValue bv = (argc == 2) ? POP() : ValInt(0);
    AKSValue dv = POP();
    uint64_t base = (uint64_t)ValToInt(bv);
    const uint8_t *ptr = NULL; size_t len = 0; uint8_t *owned = NULL;
    if (!SecReadBytesArg(dv, &ptr, &len, &owned)) { ValFree(&bv); ValFree(&dv); return -1; }
    size_t rows = (len + 15u) / 16u;
    if (rows > SIZE_MAX / 96u) { free(owned); ValFree(&bv); ValFree(&dv); return -1; }
    size_t cap = rows * 96u + 32u;
    char *out = (char *)malloc(cap);
    if (!out) { free(owned); ValFree(&bv); ValFree(&dv); return -1; }
    size_t pos = 0;
    for (size_t r = 0; r < len; r += 16) {
      pos += (size_t)snprintf(out + pos, cap - pos, "%08llx  ", (unsigned long long)(base + r));
      for (size_t c = 0; c < 16; c++) {
        if (r + c < len) pos += (size_t)snprintf(out + pos, cap - pos, "%02x ", ptr[r + c]);
        else pos += (size_t)snprintf(out + pos, cap - pos, "   ");
        if (c == 7) out[pos++] = ' ';
      }
      out[pos++] = ' '; out[pos++] = '|';
      for (size_t c = 0; c < 16 && r + c < len; c++) {
        uint8_t ch = ptr[r + c];
        out[pos++] = (ch >= 0x20 && ch <= 0x7E) ? (char)ch : '.';
      }
      out[pos++] = '|'; out[pos++] = '\n';
    }
    out[pos] = '\0';
    AKSValue res = ValStrLen(out, (int)pos);
    free(out); free(owned); ValFree(&bv); ValFree(&dv);
    PUSH(res);
    return 1;
  }

  if (strcmp(name, "EntropyBytes") == 0 && argc == 1) {
    AKSValue dv = POP();
    const uint8_t *ptr = NULL; size_t len = 0; uint8_t *owned = NULL;
    if (!SecReadBytesArg(dv, &ptr, &len, &owned)) { ValFree(&dv); return -1; }
    double e = CalcShannonEntropy(ptr, len);
    free(owned); ValFree(&dv);
    PUSH(ValFloat(e));
    return 1;
  }

  if (strcmp(name, "CyclicPattern") == 0 && argc == 1) {
    AKSValue lv = POP();
    int64_t n = ValToInt(lv);
    ValFree(&lv);
    if (n < 0 || n > 65536) return -1;
    char *pat = BuildCyclicPattern((size_t)n);
    if (!pat) return -1;
    AKSValue sv = ValStrLen(pat, (int)n);
    free(pat);
    PUSH(sv);
    return 1;
  }

  if (strcmp(name, "CyclicFind") == 0 && argc == 1) {
    AKSValue v = POP();
    uint8_t sub[4];
    if (ValKind(v) == VALINT) {
      WrU32(sub, (uint32_t)ValToInt(v), 0);
    } else if (ValKind(v) == VALSTR && ValToStrPtr(v) && ValToStrPtr(v)->len >= 4) {
      memcpy(sub, ValToStrPtr(v)->data, 4);
    } else {
      ValFree(&v);
      PUSH(ValInt(-1));
      return 1;
    }
    ValFree(&v);
    char *pat = BuildCyclicPattern(20480u);
    int64_t found = -1;
    if (pat) {
      for (size_t i = 0; i + 4 <= 20480u; i++) {
        if (memcmp(pat + i, sub, 4) == 0) { found = (int64_t)i; break; }
      }
      free(pat);
    }
    PUSH(ValInt(found));
    return 1;
  }

  if (strcmp(name, "ConstTimeEq") == 0 && argc == 2) {
    AKSValue bv = POP(); AKSValue av = POP();
    const uint8_t *ap = NULL, *bp = NULL; size_t al = 0, bl = 0;
    uint8_t *ao = NULL, *bo = NULL;
    if (!SecReadBytesArg(av, &ap, &al, &ao) || !SecReadBytesArg(bv, &bp, &bl, &bo)) {
      free(ao); free(bo); ValFree(&bv); ValFree(&av); return -1;
    }
    int eq = (al == bl) && AksCryptoConstTimeMemEq(ap, bp, al);
    free(ao); free(bo); ValFree(&bv); ValFree(&av);
    PUSH(ValBool(eq));
    return 1;
  }

  if (strcmp(name, "BinInspect") == 0 && argc == 1) {
    AKSValue dv = POP();
    const uint8_t *ptr = NULL; size_t len = 0; uint8_t *owned = NULL;
    if (!SecReadBytesArg(dv, &ptr, &len, &owned)) { ValFree(&dv); return -1; }
    AKSValue res = InspectBinaryBuffer(ptr, len);
    free(owned); ValFree(&dv);
    PUSH(res);
    return 1;
  }

  if (strcmp(name, "BinInspectFile") == 0 && argc == 1) {
    AKSValue pv = POP();
    if (ValKind(pv) != VALSTR || !ValToStrPtr(pv)) { ValFree(&pv); return -1; }
    size_t len = 0;
    uint8_t *buf = SecReadFileBytes(ValToStrPtr(pv)->data, &len);
    ValFree(&pv);
    if (!buf) { PUSH(ValNull()); return 1; }
    AKSValue res = InspectBinaryBuffer(buf, len);
    free(buf);
    PUSH(res);
    return 1;
  }

  if (strcmp(name, "PcapParse") == 0 && argc == 1) {
    AKSValue dv = POP();
    const uint8_t *ptr = NULL; size_t len = 0; uint8_t *owned = NULL;
    if (!SecReadBytesArg(dv, &ptr, &len, &owned)) { ValFree(&dv); return -1; }
    AKSValue res = ParsePcapBuffer(ptr, len);
    free(owned); ValFree(&dv);
    PUSH(res);
    return 1;
  }

  if (strcmp(name, "PcapRead") == 0 && argc == 1) {
    AKSValue pv = POP();
    if (ValKind(pv) != VALSTR || !ValToStrPtr(pv)) { ValFree(&pv); return -1; }
    size_t len = 0;
    uint8_t *buf = SecReadFileBytes(ValToStrPtr(pv)->data, &len);
    ValFree(&pv);
    if (!buf) { PUSH(ValNull()); return 1; }
    AKSValue res = ParsePcapBuffer(buf, len);
    free(buf);
    PUSH(res);
    return 1;
  }

  if (strcmp(name, "PcapWrite") == 0 && argc == 2) {
    AKSValue pkts_v = POP();
    AKSValue path_v = POP();
    if (ValKind(path_v) != VALSTR || !ValToStrPtr(path_v) ||
        ValKind(pkts_v) != VALARR || !ValToArr(pkts_v)) {
      ValFree(&pkts_v); ValFree(&path_v);
      return -1;
    }
    AKSArray *pa = ValToArr(pkts_v);
    FILE *fo = fopen(ValToStrPtr(path_v)->data, "wb");
    if (!fo) {
      ValFree(&pkts_v); ValFree(&path_v);
      PUSH(ValBool(0));
      return 1;
    }
    uint8_t ghdr[24];
    WrU32(ghdr + 0, 0xa1b2c3d4u, 0);
    WrU16(ghdr + 4, 2, 0);
    WrU16(ghdr + 6, 4, 0);
    WrU32(ghdr + 8, 0, 0);
    WrU32(ghdr + 12, 0, 0);
    WrU32(ghdr + 16, 65535u, 0);
    WrU32(ghdr + 20, 1u, 0); /* Ethernet */
    int ok = (fwrite(ghdr, 1, 24, fo) == 24);
    for (int i = 0; ok && i < pa->count; i++) {
      AKSValue item = pa->items[i];
      const uint8_t *pbytes = NULL; size_t plen = 0; uint8_t *owned = NULL;
      uint32_t ts_sec = 0, ts_usec = 0;
      if (ValKind(item) == VALSTRUCT && ValToObj(item)) {
        AKSStruct *ps = ValToObj(item);
        AKSValue raw_v = ValNull();
        for (int fi = 0; fi < ps->fieldcount; fi++) {
          if (strcmp(ps->fieldnames[fi], "ts_sec") == 0) ts_sec = (uint32_t)ValToInt(ps->fieldvals[fi]);
          else if (strcmp(ps->fieldnames[fi], "ts_usec") == 0) ts_usec = (uint32_t)ValToInt(ps->fieldvals[fi]);
          else if (strcmp(ps->fieldnames[fi], "raw") == 0) raw_v = ps->fieldvals[fi];
        }
        if (ValKind(raw_v) == VALNULL) {
          for (int fi = 0; fi < ps->fieldcount; fi++) {
            if (strcmp(ps->fieldnames[fi], "payload") == 0) raw_v = ps->fieldvals[fi];
          }
        }
        if (!SecReadBytesArg(raw_v, &pbytes, &plen, &owned)) { ok = 0; break; }
      } else if (!SecReadBytesArg(item, &pbytes, &plen, &owned)) {
        ok = 0; break;
      }
      uint8_t rhdr[16];
      WrU32(rhdr + 0, ts_sec, 0);
      WrU32(rhdr + 4, ts_usec, 0);
      WrU32(rhdr + 8, (uint32_t)plen, 0);
      WrU32(rhdr + 12, (uint32_t)plen, 0);
      if (fwrite(rhdr, 1, 16, fo) != 16 ||
          (plen > 0 && fwrite(pbytes, 1, plen, fo) != plen)) {
        ok = 0;
      }
      free(owned);
    }
    if (fclose(fo) != 0) ok = 0;
    ValFree(&pkts_v); ValFree(&path_v);
    PUSH(ValBool(ok));
    return 1;
  }

  if (strcmp(name, "ReadBytes") == 0 && argc == 1) {
    AKSValue pv = POP();
    if (ValKind(pv) != VALSTR || !ValToStrPtr(pv)) { ValFree(&pv); return -1; }
    size_t len = 0;
    uint8_t *buf = SecReadFileBytes(ValToStrPtr(pv)->data, &len);
    ValFree(&pv);
    if (!buf) { PUSH(ValNull()); return 1; }
    AKSValue rv = ValStrLen((const char *)buf, (int)len);
    free(buf);
    PUSH(rv);
    return 1;
  }

  if (strcmp(name, "X509ParseFile") == 0 && argc == 1) {
    AKSValue pv = POP();
    if (ValKind(pv) != VALSTR || !ValToStrPtr(pv)) { ValFree(&pv); return -1; }
    size_t len = 0;
    uint8_t *buf = SecReadFileBytes(ValToStrPtr(pv)->data, &len);
    ValFree(&pv);
    if (!buf) { PUSH(ValNull()); return 1; }
    AKSValue res = ParseX509Buffer(buf, len);
    free(buf);
    PUSH(res);
    return 1;
  }

  if (strcmp(name, "X509ParseInfo") == 0 && argc == 1) {
    AKSValue dv = POP();
    const uint8_t *ptr = NULL; size_t len = 0; uint8_t *owned = NULL;
    if (!SecReadBytesArg(dv, &ptr, &len, &owned)) { ValFree(&dv); return -1; }
    AKSValue res = ParseX509Buffer(ptr, len);
    free(owned); ValFree(&dv);
    PUSH(res);
    return 1;
  }

  if (strcmp(name, "TlsInspect") == 0 && argc == 1) {
    AKSValue tv = POP();
    int tls_id = (int)ValToInt(tv);
    ValFree(&tv);
    char cip[128] = {0};
    uint8_t *der = NULL; size_t der_len = 0;
    int verified = 0;
    int ok = AksGetTlsCertInfo(tls_id, cip, sizeof(cip), &verified, &der, &der_len);
    AKSValue sv = ValStruct("TlsInfo");
    AKSStruct *s = ValToObj(sv);
    AKSValue x = (der && der_len > 0) ? ParseX509Buffer(der, der_len) : ValNull();
    const char *sub = "", *iss = "", *san = "", *na = "";
    if (ValKind(x) == VALSTRUCT && ValToObj(x)) {
      AKSStruct *xs = ValToObj(x);
      for (int fi = 0; fi < xs->fieldcount; fi++) {
        if (ValKind(xs->fieldvals[fi]) == VALSTR && ValToStrPtr(xs->fieldvals[fi])) {
          const char *fv = ValToStrPtr(xs->fieldvals[fi])->data;
          if (strcmp(xs->fieldnames[fi], "subject") == 0) sub = fv;
          else if (strcmp(xs->fieldnames[fi], "issuer") == 0) iss = fv;
          else if (strcmp(xs->fieldnames[fi], "san") == 0) san = fv;
          else if (strcmp(xs->fieldnames[fi], "not_after") == 0) na = fv;
        }
      }
    }
    SetStructBool(s, "valid", ok);
    SetStructStr(s, "subject", sub);
    SetStructStr(s, "issuer", iss);
    SetStructStr(s, "san", san);
    SetStructStr(s, "cipher", cip);
    SetStructStr(s, "not_after", na);
    SetStructBool(s, "verified", verified);
    if (ValKind(x) != VALNULL) {
      if (!AksStructAppendField(s, "cert", x)) ValFree(&x);
    } else {
      ValFree(&x);
    }
    free(der);
    PUSH(sv);
    return 1;
  }

  if (strcmp(name, "JwtDecode") == 0 && argc == 1) {
    AKSValue tv = POP();
    if (ValKind(tv) != VALSTR || !ValToStrPtr(tv)) { ValFree(&tv); return -1; }
    const char *p1, *p2, *p3; size_t l1, l2, l3;
    if (!SplitJwtToken(ValToStrPtr(tv)->data, &p1, &l1, &p2, &l2, &p3, &l3)) {
      ValFree(&tv); PUSH(ValNull()); return 1;
    }
    char *b1 = B64UrlToStd(p1, l1), *b2 = B64UrlToStd(p2, l2);
    size_t hlen = 0, plen = 0;
    uint8_t *hd = b1 ? Base64DecodeStr(b1, &hlen) : NULL;
    uint8_t *pd = b2 ? Base64DecodeStr(b2, &plen) : NULL;
    AKSValue sv = ValStruct("JwtToken");
    AKSStruct *s = ValToObj(sv);
    AKSValue hv = ValStrLen(hd ? (const char *)hd : "", (int)hlen);
    AKSValue pv = ValStrLen(pd ? (const char *)pd : "", (int)plen);
    if (!AksStructAppendField(s, "header", hv)) ValFree(&hv);
    if (!AksStructAppendField(s, "payload", pv)) ValFree(&pv);
    free(b1); free(b2); free(hd); free(pd);
    ValFree(&tv);
    PUSH(sv);
    return 1;
  }

  if (strcmp(name, "JwtVerifyHs256") == 0 && argc == 2) {
    AKSValue sec_v = POP(); AKSValue tok_v = POP();
    if (ValKind(tok_v) != VALSTR || !ValToStrPtr(tok_v)) {
      ValFree(&sec_v); ValFree(&tok_v); return -1;
    }
    const uint8_t *kptr = NULL; size_t klen = 0; uint8_t *kown = NULL;
    if (!SecReadBytesArg(sec_v, &kptr, &klen, &kown)) {
      ValFree(&sec_v); ValFree(&tok_v); return -1;
    }
    const char *tok = ValToStrPtr(tok_v)->data;
    const char *p1, *p2, *p3; size_t l1, l2, l3;
    int valid = 0;
    if (SplitJwtToken(tok, &p1, &l1, &p2, &l2, &p3, &l3) && l3 > 0) {
      char *b1 = B64UrlToStd(p1, l1);
      size_t hlen = 0;
      uint8_t *hdr = b1 ? Base64DecodeStr(b1, &hlen) : NULL;
      int alg_ok = (hdr && hlen > 0 && strstr((const char *)hdr, "\"HS256\"") != NULL);
      char *b3 = alg_ok ? B64UrlToStd(p3, l3) : NULL;
      size_t slen = 0;
      uint8_t *sig = b3 ? Base64DecodeStr(b3, &slen) : NULL;
      uint8_t mac[32];
      size_t msg_len = l1 + 1u + l2;
      if (alg_ok && sig && slen == 32 &&
          CryptoHMAC(BCRYPT_SHA256_ALGORITHM, kptr, klen,
                     (const uint8_t *)tok, msg_len, mac, 32)) {
        valid = AksCryptoConstTimeMemEq(mac, sig, 32);
      }
      free(b1); free(hdr); free(b3); free(sig);
    }
    free(kown); ValFree(&sec_v); ValFree(&tok_v);
    PUSH(ValBool(valid));
    return 1;
  }

  if (strcmp(name, "JwtVerifyEd25519") == 0 && argc == 2) {
    AKSValue pk_v = POP(); AKSValue tok_v = POP();
    if (ValKind(tok_v) != VALSTR || !ValToStrPtr(tok_v)) {
      ValFree(&pk_v); ValFree(&tok_v); return -1;
    }
    uint8_t pk[32];
    int pk_ok = 0;
    if (ValKind(pk_v) == VALSTR && ValToStrPtr(pk_v)) {
      AKSString *ps = ValToStrPtr(pk_v);
      if (ps->len == 32) { memcpy(pk, ps->data, 32); pk_ok = 1; }
      else pk_ok = AksLoadHexKeyOrArg(ps->data, pk, 32);
    }
    const char *tok = ValToStrPtr(tok_v)->data;
    const char *p1, *p2, *p3; size_t l1, l2, l3;
    int valid = 0;
    if (pk_ok && SplitJwtToken(tok, &p1, &l1, &p2, &l2, &p3, &l3) && l3 > 0) {
      char *b1 = B64UrlToStd(p1, l1);
      size_t hlen = 0;
      uint8_t *hdr = b1 ? Base64DecodeStr(b1, &hlen) : NULL;
      int alg_ok = (hdr && hlen > 0 && strstr((const char *)hdr, "\"EdDSA\"") != NULL);
      char *b3 = alg_ok ? B64UrlToStd(p3, l3) : NULL;
      size_t slen = 0;
      uint8_t *sig = b3 ? Base64DecodeStr(b3, &slen) : NULL;
      size_t msg_len = l1 + 1u + l2;
      if (sig && slen == 64) {
        size_t sm_len = 64u + msg_len;
        uint8_t *sm = (uint8_t *)malloc(sm_len);
        uint8_t *opened = (uint8_t *)malloc(sm_len);
        if (sm && opened) {
          memcpy(sm, sig, 64);
          memcpy(sm + 64, tok, msg_len);
          uint64_t mlen = 0;
          if (AksCryptoSignOpen(opened, &mlen, sm, (uint64_t)sm_len, pk) == 0 &&
              mlen == (uint64_t)msg_len) {
            valid = 1;
          }
        }
        free(sm); free(opened);
      }
      free(b1); free(hdr); free(b3); free(sig);
    }
    ValFree(&pk_v); ValFree(&tok_v);
    PUSH(ValBool(valid));
    return 1;
  }

  int re_rc = ExecuteStdlibSecRe(vm, task, name, argc, stacktopptr);
  if (re_rc != 0) return re_rc;
  int pr_rc = ExecuteStdlibSecProto(vm, task, name, argc, stacktopptr);
  if (pr_rc != 0) return pr_rc;
  return 0;
}
