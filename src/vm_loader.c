// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "vm_internal.h"
#include "cap_sandbox.h"
extern int gRequireSignedBytecode;
extern uint8_t gVerifyPubkey[32];
extern int gVerifyPubkeySet;
#include "mir_autopar.h"

static void VMRegisterStruct(VM *vm, const char *name, int fc, char **fnames, char **ftypes);

int VMGenerateFlamegraphSVG(VM *vm, const char *filepath) {
  if (!vm || !filepath) return 0;
  FILE *f = fopen(filepath, "w");
  if (!f) return 0;

  if (vm->flame_node_count == 0) {
    uint64_t total_calls = 0;
    for (int i = 0; i < vm->fncount; i++) {
      if (i < vm->fncallcounts_cap && vm->fncallcounts[i] > 0) {
        total_calls += vm->fncallcounts[i];
      }
    }
    if (total_calls == 0) total_calls = 100;
    
    snprintf(vm->flame_nodes[0].name, sizeof(vm->flame_nodes[0].name), "root");
    vm->flame_nodes[0].samples = total_calls;
    vm->flame_nodes[0].self_samples = 0;
    vm->flame_nodes[0].parent_idx = -1;
    vm->flame_nodes[0].depth = 0;
    vm->flame_node_count = 1;

    for (int i = 0; i < vm->fncount && vm->flame_node_count < 4090; i++) {
      if (vm->fns[i]) {
        uint64_t count = (i < vm->fncallcounts_cap && vm->fncallcounts[i] > 0) ? vm->fncallcounts[i] : 1;
        int idx = vm->flame_node_count++;
        const char *fname = vm->fns[i]->name[0] ? vm->fns[i]->name : "anonymous";
        snprintf(vm->flame_nodes[idx].name, sizeof(vm->flame_nodes[idx].name), "%s", fname);
        vm->flame_nodes[idx].samples = count;
        vm->flame_nodes[idx].self_samples = count;
        vm->flame_nodes[idx].parent_idx = 0;
        vm->flame_nodes[idx].depth = 1;
      }
    }
  }

  int total_nodes = vm->flame_node_count;
  uint64_t total_samples = 0;
  int max_depth = 0;
  for (int i = 0; i < total_nodes; i++) {
    if (vm->flame_nodes[i].depth == 0) {
      total_samples += vm->flame_nodes[i].samples;
    }
    if (vm->flame_nodes[i].depth > max_depth) {
      max_depth = vm->flame_nodes[i].depth;
    }
  }
  if (total_samples == 0) total_samples = 1;

  int width = 1200;
  int row_height = 24;
  int padding = 40;
  int height = (max_depth + 2) * row_height + padding * 2;

  fprintf(f, "<?xml version=\"1.0\" standalone=\"no\"?>\n");
  fprintf(f, "<!DOCTYPE svg PUBLIC \"-//W3C//DTD SVG 1.1//EN\" \"http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd\">\n");
  fprintf(f, "<svg version=\"1.1\" width=\"%d\" height=\"%d\" viewBox=\"0 0 %d %d\" xmlns=\"http://www.w3.org/2000/svg\">\n", width, height, width, height);
  fprintf(f, "<style type=\"text/css\">\n");
  fprintf(f, "  text { font-family: 'Segoe UI', -apple-system, BlinkMacSystemFont, Roboto, sans-serif; font-size: 12px; fill: #ffffff; pointer-events: none; }\n");
  fprintf(f, "  rect { stroke: #1e1e2e; stroke-width: 0.5; cursor: pointer; transition: opacity 0.2s; }\n");
  fprintf(f, "  rect:hover { opacity: 0.82; stroke: #ffffff; stroke-width: 1.2; }\n");
  fprintf(f, "</style>\n");
  fprintf(f, "<rect x=\"0\" y=\"0\" width=\"%d\" height=\"%d\" fill=\"#181825\" rx=\"8\"/>\n", width, height);
  fprintf(f, "<text x=\"%d\" y=\"25\" font-size=\"16\" font-weight=\"bold\" fill=\"#cdd6f4\">AKS VM Execution Flamegraph Profile</text>\n", padding);

  const char *colors[] = {
      "#f38ba8", "#fab387", "#f9e2af", "#a6e3a1", "#89dceb", "#89b4fa", "#cba6f7", "#eba0ac"
  };
  int num_colors = sizeof(colors) / sizeof(colors[0]);

  double avail_width = (double)(width - padding * 2);

  for (int d = 0; d <= max_depth; d++) {
    double current_x = (double)padding;
    for (int i = 0; i < total_nodes; i++) {
      if (vm->flame_nodes[i].depth == d) {
        double nw = ((double)vm->flame_nodes[i].samples / (double)total_samples) * avail_width;
        if (nw < 2.0) nw = 2.0;
        double nx = current_x;
        current_x += nw;

        int y = height - padding - (d + 1) * row_height;
        const char *col = colors[i % num_colors];
        double pct = ((double)vm->flame_nodes[i].samples / (double)total_samples) * 100.0;
        
        fprintf(f, "<g>\n");
        fprintf(f, "  <title>%s (%llu samples, %.2f%%, self: %llu)</title>\n",
                vm->flame_nodes[i].name,
                (unsigned long long)vm->flame_nodes[i].samples,
                pct,
                (unsigned long long)vm->flame_nodes[i].self_samples);
        fprintf(f, "  <rect x=\"%.2f\" y=\"%d\" width=\"%.2f\" height=\"%d\" fill=\"%s\" rx=\"3\"/>\n",
                nx, y, nw, row_height - 2, col);
        if (nw > 35.0) {
          fprintf(f, "  <clipPath id=\"cp%d\"><rect x=\"%.2f\" y=\"%d\" width=\"%.2f\" height=\"%d\"/></clipPath>\n",
                  i, nx + 3, y, nw - 6, row_height - 2);
          fprintf(f, "  <text x=\"%.2f\" y=\"%d\" clip-path=\"url(#cp%d)\">%s (%.1f%%)</text>\n",
                  nx + 5, y + 15, i, vm->flame_nodes[i].name, pct);
        }
        fprintf(f, "</g>\n");
      }
    }
  }

  fprintf(f, "</svg>\n");
  fclose(f);
  return 1;
}

void VMInjectNatives(VM *vm) {
  for (int i = 0; i < vm->registered_natives_count; i++) {
    const char *name = vm->registered_natives[i].name;
    // Check if function already exists in vm->fns
    int fnid = -1;
    for (int f = 0; f < vm->fncount; f++) {
      if (vm->fns[f] && strcmp(vm->fns[f]->name, name) == 0) {
        fnid = f;
        break;
      }
    }
    if (fnid < 0) {
      if (vm->fncount >= MAXFNS) {
        fprintf(stderr,
                "VM warning: Cannot inject native %s, fn limit reached\n",
                name);
        continue;
      }
      FnProto *destfn = calloc(1, sizeof(FnProto));
      if (!destfn)
        continue;
      strncpy(destfn->name, name, 127);
      destfn->id = vm->fncount;
      destfn->paramcount = 0;
      destfn->localcount = 0;
      destfn->scopedepth = 0;
      VMEnsureFnCap(vm, vm->fncount + 1);
      vm->fns[vm->fncount] = destfn;
      fnid = vm->fncount;
      vm->fncount++;
    }

    // Check if global variable already exists in vm->globals
    int gidx = -1;
    for (int g = 0; g < vm->globalcount; g++) {
      if (strcmp(vm->globals[g].name, name) == 0) {
        gidx = g;
        break;
      }
    }
    if (gidx >= 0) {
      ValFree(&vm->globals[gidx].val);
      vm->globals[gidx].val = ValFn(fnid);
    } else {
      if (vm->globalcount < MAXGLOBALS) {
        vm->globals[vm->globalcount].name = strdup(name);
        vm->globals[vm->globalcount].val = ValFn(fnid);
        vm->globalcount++;
      } else {
        fprintf(stderr,
                "VM warning: Cannot inject native global %s, global limit "
                "reached\n",
                name);
      }
    }
  }
}

int VMLoad(VM *vm, const char *path) {
  if (!vm || !path)
    return 0;
  FILE *file = fopen(path, "rb");
  if (!file) {
    perror("Error opening bytecode file");
    return 0;
  }
  if (fseek(file, 0, SEEK_END) != 0) {
    fclose(file);
    return 0;
  }
  long fsize = ftell(file);
  if (fsize < 16 || fsize > 256L * 1024L * 1024L) {
    fprintf(stderr, "Error: invalid bytecode file size in %s\n", path);
    fclose(file);
    return 0;
  }
  if (fseek(file, 0, SEEK_SET) != 0) {
    fclose(file);
    return 0;
  }
  size_t sz = (size_t)fsize;
  uint8_t *buf = malloc(sz);
  if (!buf) {
    fclose(file);
    return 0;
  }
  if (fread(buf, 1, sz, file) != sz) {
    fprintf(stderr, "Error: failed to read bytecode file %s\n", path);
    free(buf);
    fclose(file);
    return 0;
  }
  fclose(file);
  int ok = VMLoadBuffer(vm, buf, sz);
  free(buf);
  return ok;
}

typedef struct {
  const uint8_t *data;
  size_t size;
  size_t offset;
} buf_reader_t;

static int BufRead(buf_reader_t *r, void *dest, size_t size) {
  if (r->offset + size > r->size)
    return 0;
  memcpy(dest, r->data + r->offset, size);
  r->offset += size;
  return 1;
}

int VMVerifyBytecode(const VM *vm) {
  if (!vm || vm->fncount < 0)
    return 0;
  for (int i = 0; i < vm->fncount; i++) {
    const FnProto *fn = vm->fns[i];
    if (!fn)
      continue;
    int count = fn->chunk.count;
    if (count < 0)
      return 0;
    if (count == 0)
      continue;
    if (!fn->chunk.code)
      return 0;
    uint8_t *valid_start = (uint8_t *)calloc((size_t)count, 1);
    if (!valid_start)
      return 0;

    int ok = 1;
    int ip = 0;
    while (ip < count) {
      uint8_t op = fn->chunk.code[ip];
      if (op > OPDEFERRET) {
        fprintf(stderr, "BytecodeVerifyError: invalid opcode %u in '%s' at %d\n",
                (unsigned)op, fn->name, ip);
        ok = 0;
        break;
      }
      valid_start[ip] = 1;
      int len = VMGetInstrLen(op, &fn->chunk.code[ip]);
      if (len <= 0 || ip + len > count) {
        fprintf(stderr, "BytecodeVerifyError: truncated opcode %u in '%s' at %d\n",
                (unsigned)op, fn->name, ip);
        ok = 0;
        break;
      }
      if ((op == OPPUSHSTR || op == OPLOADGLOBAL || op == OPSTOREGLOBAL ||
           op == OPNEWSTRUCT || op == OPGETFIELD || op == OPSETFIELD ||
           op == OPASM) &&
          len >= 3) {
        uint16_t sid = (uint16_t)((fn->chunk.code[ip + 1] << 8) |
                                  fn->chunk.code[ip + 2]);
        if (op == OPNEWSTRUCT)
          sid &= 0x7FFFu;
        if ((int)sid >= vm->strcount) {
          fprintf(stderr, "BytecodeVerifyError: string index %u OOB in '%s'\n",
                  (unsigned)sid, fn->name);
          ok = 0;
          break;
        }
      }
      if (op == OPPUSHFN && len >= 3) {
        uint16_t fid = (uint16_t)((fn->chunk.code[ip + 1] << 8) |
                                  fn->chunk.code[ip + 2]);
        if ((int)fid >= vm->fncount) {
          fprintf(stderr, "BytecodeVerifyError: fn index %u OOB in '%s'\n",
                  (unsigned)fid, fn->name);
          ok = 0;
          break;
        }
      }
      ip += len;
    }

    if (ok) {
      ip = 0;
      while (ip < count) {
        uint8_t op = fn->chunk.code[ip];
        int len = VMGetInstrLen(op, &fn->chunk.code[ip]);
        if (op == OPJUMP || op == OPJUMPIFFALSE || op == OPJUMPIFNULL ||
            op == OPTRYPUSH || op == OPCOALESCE || op == OPDEFERPUSH ||
            op == OPERRDEFERPUSH) {
          int32_t offset = (int32_t)(((uint32_t)fn->chunk.code[ip + 1] << 24) |
                                     ((uint32_t)fn->chunk.code[ip + 2] << 16) |
                                     ((uint32_t)fn->chunk.code[ip + 3] << 8) |
                                     (uint32_t)fn->chunk.code[ip + 4]);
          int64_t target = (int64_t)ip + len + (int64_t)offset;
          if (target < 0 || target >= (int64_t)count || !valid_start[target]) {
            fprintf(stderr,
                    "BytecodeVerifyError: invalid jump target %lld in '%s' at %d\n",
                    (long long)target, fn->name, ip);
            ok = 0;
            break;
          }
        } else if (op == OPSELECT && len >= 4) {
          uint16_t sc = (uint16_t)((fn->chunk.code[ip + 1] << 8) |
                                   fn->chunk.code[ip + 2]);
          uint8_t has_def = fn->chunk.code[ip + 3];
          int total_targets = (int)sc + (has_def ? 1 : 0);
          for (int t = 0; t < total_targets; t++) {
            int pos = ip + 4 + t * 2;
            int16_t rel = (int16_t)((fn->chunk.code[pos] << 8) |
                                    fn->chunk.code[pos + 1]);
            int64_t target = (int64_t)pos + 2 + (int64_t)rel;
            if (target < 0 || target >= (int64_t)count || !valid_start[target]) {
              fprintf(stderr,
                      "BytecodeVerifyError: invalid select target %lld in '%s'\n",
                      (long long)target, fn->name);
              ok = 0;
              break;
            }
          }
          if (!ok)
            break;
        }
        ip += len;
      }
    }
    free(valid_start);
    if (!ok)
      return 0;
  }
  return 1;
}

int VMLoadBuffer(VM *vm, const uint8_t *buffer, size_t size) {
  int is_signed = 0, sig_cap_enf = 0;
  uint32_t sig_cap_mask = AKS_CAP_ALL;
  size_t payload_off = 0, payload_len = size;
  char roe_buf[2048];
  if (!AksBytecodeVerifyBufferEx(buffer, size, gVerifyPubkeySet ? gVerifyPubkey : NULL,
                                 gRequireSignedBytecode, &is_signed, &sig_cap_mask,
                                 &sig_cap_enf, &payload_off, &payload_len,
                                 roe_buf, sizeof(roe_buf))) {
    return 0;
  }
  if (roe_buf[0]) {
    extern int gSandboxEnabled;
    AksCapSetRoeLock(0);
    AksCapResetRules();
    if (!AksCapApplyRoeString(roe_buf)) {
      fprintf(stderr, "Security error: failed to apply embedded ROE policy\n");
      return 0;
    }
    AksCapSetRoeLock(1);
    gLockdownMode = 1;
    gSandboxEnabled = 1;
    sig_cap_enf = 1;
  }
  if ((is_signed || roe_buf[0]) && sig_cap_enf && vm) {
    uint32_t base = vm->default_cap_enforced ? vm->default_cap_mask : AKS_CAP_ALL;
    vm->default_cap_enforced = 1;
    vm->default_cap_mask = base & sig_cap_mask;
    if (vm->maintask) {
      uint32_t tbase = vm->maintask->cap_enforced ? vm->maintask->cap_mask : AKS_CAP_ALL;
      vm->maintask->cap_enforced = 1;
      vm->maintask->cap_mask = tbase & sig_cap_mask;
    }
  }
  buf_reader_t r = {buffer + payload_off, payload_len, 0};
  uint32_t magic;
  uint16_t version;
  uint16_t flags;
  uint32_t fncount;
  uint32_t strcount;

  if (!BufRead(&r, &magic, 4) || !BufRead(&r, &version, 2) ||
      !BufRead(&r, &flags, 2) || !BufRead(&r, &fncount, 4) ||
      !BufRead(&r, &strcount, 4)) {
    fprintf(stderr, "Error: failed to read bytecode header in buffer\n");
    return 0;
  }

  if (magic == 0x42534B41 && size >= sizeof(BcaHeader) && size - sizeof(BcaHeader) >= 16) {
    /* Buffer has AKSBCA01 cache header; skip past it to read bytecode payload */
    r.offset = sizeof(BcaHeader);
    if (!BufRead(&r, &magic, 4) || !BufRead(&r, &version, 2) ||
        !BufRead(&r, &flags, 2) || !BufRead(&r, &fncount, 4) ||
        !BufRead(&r, &strcount, 4)) {
      fprintf(stderr, "Error: failed to read bytecode header after BCA header in buffer\n");
      return 0;
    }
  }

  if (magic != AKSMAGIC) {
    fprintf(stderr,
            "Error: invalid magic number: expected 0x%08X, got 0x%08X\n",
            AKSMAGIC, magic);
    return 0;
  }

  if (version != AKSVERSION) {
    fprintf(stderr, "Error: version mismatch: expected %d, got %d\n",
            AKSVERSION, version);
    return 0;
  }

  size_t remaining = r.size - r.offset;
  if (strcount > 1048576u || fncount > 1048576u ||
      (size_t)strcount > remaining / 4u || (size_t)fncount > remaining / 16u) {
    fprintf(stderr, "Error: bytecode pool counts exceed safe limits\n");
    return 0;
  }

  // load string pool
  vm->strpool = strcount > 0 ? calloc(strcount, sizeof(char *)) : NULL;
  if (strcount > 0 && !vm->strpool) {
    vm->strcount = 0;
    return 0;
  }
  vm->strcount = (int)strcount;
  for (uint32_t i = 0; i < strcount; i++) {
    uint32_t len;
    if (!BufRead(&r, &len, 4)) {
      fprintf(stderr, "Error: failed to read string length from buffer\n");
      return 0;
    }
    if ((size_t)len > r.size - r.offset) {
      fprintf(stderr, "Error: string length exceeds remaining bytecode buffer\n");
      return 0;
    }
    char *str = malloc((size_t)len + 1);
    if (!str || !BufRead(&r, str, len)) {
      fprintf(stderr, "Error: failed to read string content from buffer\n");
      free(str);
      return 0;
    }
    str[len] = '\0';
    vm->strpool[i] = str;
  }

  // load function chunks
  if (!VMEnsureFnCap(vm, (int)fncount)) {
    fprintf(stderr, "Error: failed to allocate function table\n");
    return 0;
  }
  for (uint32_t k = 0; k < fncount; k++) {
    vm->fns[k] = NULL;
  }
  vm->fncount = (int)fncount;
  for (uint32_t i = 0; i < fncount; i++) {
    uint32_t namelen;
    if (!BufRead(&r, &namelen, 4) || (size_t)namelen > r.size - r.offset) {
      fprintf(stderr,
              "Error: failed to read function name length from buffer\n");
      return 0;
    }
    char *fnname = malloc((size_t)namelen + 1);
    if (!fnname || !BufRead(&r, fnname, namelen)) {
      fprintf(stderr, "Error: failed to read function name from buffer\n");
      free(fnname);
      return 0;
    }
    fnname[namelen] = '\0';

    uint32_t paramcount;
    if (!BufRead(&r, &paramcount, 4) || paramcount > 65536u) {
      fprintf(stderr, "Error: failed to read parameter count from buffer\n");
      free(fnname);
      return 0;
    }

    uint32_t localcount;
    if (!BufRead(&r, &localcount, 4) || localcount > 1048576u) {
      fprintf(stderr, "Error: failed to read local count from buffer\n");
      free(fnname);
      return 0;
    }

    uint32_t codesize;
    if (!BufRead(&r, &codesize, 4) || (size_t)codesize > r.size - r.offset) {
      fprintf(stderr, "Error: failed to read code size from buffer\n");
      free(fnname);
      return 0;
    }

    uint8_t *code = codesize > 0 ? malloc(codesize) : NULL;
    if ((codesize > 0 && !code) || (codesize > 0 && !BufRead(&r, code, codesize))) {
      fprintf(stderr, "Error: failed to read code bytecode from buffer\n");
      free(fnname);
      free(code);
      return 0;
    }

    FnProto *fn = calloc(1, sizeof(FnProto));
    if (!fn) {
      free(fnname);
      free(code);
      return 0;
    }
    strncpy(fn->name, fnname, 127);
    free(fnname);
    fn->id = (int)i;
    fn->paramcount = (int)paramcount;
    fn->localcount = (int)localcount;
    FnEnsureLocals(fn, (int)(localcount > paramcount ? localcount : paramcount));
    fn->chunk.code = code;
    fn->chunk.count = (int)codesize;
    fn->chunk.cap = (int)codesize;
    if (codesize > 0) {
      fn->chunk.lines = calloc(codesize, sizeof(int));
      fn->chunk.globalcache = malloc(codesize * sizeof(int));
      if (fn->chunk.globalcache) {
        for (int k = 0; k < (int)codesize; k++)
          fn->chunk.globalcache[k] = -1;
      }
      fn->chunk.fieldcache = malloc(codesize * sizeof(int));
      if (fn->chunk.fieldcache) {
        for (int k = 0; k < (int)codesize; k++)
          fn->chunk.fieldcache[k] = -1;
      }
      fn->chunk.loopcounters = calloc(codesize, sizeof(int));
      fn->chunk.executed = calloc(codesize, sizeof(uint8_t));
    }

    uint8_t isasync = 0;
    if (!BufRead(&r, &isasync, 1)) {
      fprintf(stderr, "Error: failed to read isasync from buffer\n");
      free(code);
      free(fn->chunk.lines); free(fn->chunk.globalcache);
      free(fn->chunk.fieldcache); free(fn->chunk.loopcounters); free(fn->chunk.executed);
      free(fn->locals); free(fn);
      return 0;
    }
    fn->isasync = (isasync & 1) ? 1 : 0;
    if ((flags & 1) && (isasync & 2)) {
      uint32_t cmask = 0;
      if (!BufRead(&r, &cmask, 4)) {
        free(code); free(fn->chunk.lines); free(fn->chunk.globalcache);
        free(fn->chunk.fieldcache); free(fn->chunk.loopcounters);
        free(fn->locals); free(fn); return 0;
      }
      fn->has_cap_spec = 1;
      fn->cap_mask = cmask;
    }

    for (int p = 0; p < (int)paramcount; p++) {
      uint32_t plen = 0;
      if (!BufRead(&r, &plen, 4) || (size_t)plen > r.size - r.offset) {
        fprintf(stderr,
                "Error: failed to read parameter name length from buffer\n");
        free(code);
        free(fn->chunk.lines); free(fn->chunk.globalcache);
        free(fn->chunk.fieldcache); free(fn->chunk.loopcounters);
        free(fn->locals); free(fn);
        return 0;
      }
      char *pname = malloc((size_t)plen + 1);
      if (!pname || !BufRead(&r, pname, plen)) {
        fprintf(stderr, "Error: failed to read parameter name from buffer\n");
        free(pname);
        free(code);
        free(fn->chunk.lines); free(fn->chunk.globalcache);
        free(fn->chunk.fieldcache); free(fn->chunk.loopcounters);
        free(fn->locals); free(fn);
        return 0;
      }
      pname[plen] = '\0';
      if (fn->locals && p < fn->localcount) {
        strncpy(fn->locals[p].name, pname, 127);
        fn->locals[p].slot = p;
      }
      free(pname);
    }

    uint32_t flen = 0;
    if (!BufRead(&r, &flen, 4) || (size_t)flen > r.size - r.offset) {
      fprintf(stderr, "Error: failed to read file_name length from buffer\n");
      free(code);
      free(fn->chunk.lines); free(fn->chunk.globalcache);
      free(fn->chunk.fieldcache); free(fn->chunk.loopcounters);
      free(fn->locals); free(fn);
      return 0;
    }
    if (flen > 0) {
      char *fname = malloc((size_t)flen + 1);
      if (!fname || !BufRead(&r, fname, flen)) {
        fprintf(stderr, "Error: failed to read file_name from buffer\n");
        free(fname);
        free(code);
        free(fn->chunk.lines); free(fn->chunk.globalcache);
        free(fn->chunk.fieldcache); free(fn->chunk.loopcounters);
        free(fn->locals); free(fn);
        return 0;
      }
      fname[flen] = '\0';
      strncpy(fn->file_name, fname, sizeof(fn->file_name) - 1);
      fn->file_name[sizeof(fn->file_name) - 1] = '\0';
      free(fname);
    } else {
      fn->file_name[0] = '\0';
    }

    if (codesize > 0) {
      if ((size_t)codesize * sizeof(int) > r.size - r.offset ||
          !fn->chunk.lines ||
          !BufRead(&r, fn->chunk.lines, (size_t)codesize * sizeof(int))) {
        fprintf(stderr, "Error: failed to read lines array from buffer\n");
        free(code);
        free(fn->chunk.lines); free(fn->chunk.globalcache);
        free(fn->chunk.fieldcache); free(fn->chunk.loopcounters);
        free(fn->locals); free(fn);
        return 0;
      }
    }

    VMEnsureFnCap(vm, (int)i + 1);
    vm->fns[i] = fn;
  }

  if (!VMVerifyBytecode(vm)) {
    return 0;
  }

  for (uint32_t i = 0; i < fncount; i++) {
    if (vm->fns[i]) {
      TranslateToRegister(vm, vm->fns[i]);
    }
  }

  uint32_t structcount = 0;
  if (BufRead(&r, &structcount, 4)) {
    if (structcount > 65536u) {
      fprintf(stderr, "Error: structcount exceeds safe limits\n");
      return 0;
    }
    VMEnsureStructCap(vm, (int)structcount);
    for (uint32_t i = 0; i < structcount; i++) {
      uint32_t namelen = 0;
      if (!BufRead(&r, &namelen, 4) || (size_t)namelen > r.size - r.offset)
        break;
      char *sname = malloc((size_t)namelen + 1);
      if (!sname || !BufRead(&r, sname, namelen)) {
        free(sname);
        break;
      }
      sname[namelen] = '\0';

      uint32_t fc = 0;
      if (!BufRead(&r, &fc, 4) || fc > 4096u) {
        free(sname);
        break;
      }

      char **fnames = fc > 0 ? calloc(fc, sizeof(char *)) : NULL;
      char **ftypes = fc > 0 ? calloc(fc, sizeof(char *)) : NULL;
      int success = (fc == 0 || (fnames && ftypes)) ? 1 : 0;
      for (uint32_t j = 0; j < fc && success; j++) {
        uint32_t fnlen = 0;
        if (!BufRead(&r, &fnlen, 4) || (size_t)fnlen > r.size - r.offset) {
          success = 0;
          break;
        }
        fnames[j] = malloc((size_t)fnlen + 1);
        if (!fnames[j] || !BufRead(&r, fnames[j], fnlen)) {
          free(fnames[j]);
          fnames[j] = NULL;
          success = 0;
          break;
        }
        fnames[j][fnlen] = '\0';

        uint32_t ftlen = 0;
        if (!BufRead(&r, &ftlen, 4) || (size_t)ftlen > r.size - r.offset) {
          success = 0;
          break;
        }
        ftypes[j] = malloc((size_t)ftlen + 1);
        if (!ftypes[j] || !BufRead(&r, ftypes[j], ftlen)) {
          free(ftypes[j]);
          ftypes[j] = NULL;
          success = 0;
          break;
        }
        ftypes[j][ftlen] = '\0';
      }

      uint32_t ic = 0;
      if (!BufRead(&r, &ic, 4) || ic > 4096u) {
        success = 0;
      }
      for (uint32_t j = 0; j < ic && success; j++) {
        uint32_t inlen = 0;
        if (!BufRead(&r, &inlen, 4) || (size_t)inlen > r.size - r.offset) {
          success = 0;
          break;
        }
        char *iname = malloc((size_t)inlen + 1);
        if (!iname || !BufRead(&r, iname, inlen)) {
          free(iname);
          success = 0;
          break;
        }
        free(iname);
      }

      if (success) {
        VMRegisterStruct(vm, sname, (int)fc, fnames, ftypes);
        if (vm->structcount < vm->structcap) {
          int si = vm->structcount++;
          snprintf(vm->structs[si].name, sizeof(vm->structs[si].name), "%s", sname);
          vm->structs[si].fc = (int)fc;
          vm->structs[si].fnames = fc > 0 ? malloc(((size_t)fc + 1) * sizeof(char *)) : NULL;
          vm->structs[si].ftypes = fc > 0 ? malloc(((size_t)fc + 1) * sizeof(char *)) : NULL;
          for (uint32_t j = 0; j < fc; j++) {
            if (vm->structs[si].fnames) vm->structs[si].fnames[j] = fnames && fnames[j] ? strdup(fnames[j]) : strdup("");
            if (vm->structs[si].ftypes) vm->structs[si].ftypes[j] = ftypes && ftypes[j] ? strdup(ftypes[j]) : strdup("any");
          }
        }
      }

      for (uint32_t j = 0; j < fc; j++) {
        if (fnames) free(fnames[j]);
        if (ftypes) free(ftypes[j]);
      }
      free(fnames);
      free(ftypes);
      free(sname);
    }
  }

  VMInjectNatives(vm);
  return 1;
}

static void VMRegisterStruct(VM *vm, const char *name, int fc, char **fnames,
                             char **ftypes) {
  AKSStruct *meta = calloc(1, sizeof(AKSStruct));
  AtomicIncrement(&gactivestructs);
  meta->typename = strdup("StructType");
  meta->refcount = 1;
  meta->fieldcount = 3;
  meta->fieldnames = malloc(3 * sizeof(char *));
  meta->fieldnames[0] = strdup("name");
  meta->fieldnames[1] = strdup("fields");
  meta->fieldnames[2] = strdup("types");

  meta->fieldvals = malloc(3 * sizeof(AKSValue));
  meta->fieldvals[0] = ValStr(name);

  AKSValue fields_arr = ValArr(fc);
  ValToArr(fields_arr)->count = fc;
  for (int j = 0; j < fc; j++) {
    ValToArr(fields_arr)->items[j] = ValStr(fnames[j]);
  }
  meta->fieldvals[1] = fields_arr;

  AKSValue types_arr = ValArr(fc);
  ValToArr(types_arr)->count = fc;
  for (int j = 0; j < fc; j++) {
    ValToArr(types_arr)->items[j] = ValStr(ftypes[j]);
  }
  meta->fieldvals[2] = types_arr;

  AKSValue metaval =
      ((uint64_t)0xFFF6 << 48) | ((uintptr_t)meta & 0x0000FFFFFFFFFFFFULL);

  int found = -1;
  for (int g = 0; g < vm->globalcount; g++) {
    if (strcmp(vm->globals[g].name, name) == 0) {
      found = g;
      break;
    }
  }
  if (found >= 0) {
    ValFree(&vm->globals[found].val);
    vm->globals[found].val = metaval;
  } else if (vm->globalcount < MAXGLOBALS) {
    vm->globals[vm->globalcount].name = strdup(name);
    vm->globals[vm->globalcount].val = metaval;
    vm->globalcount++;
  } else {
    fprintf(stderr, "VM warning: Cannot register metadata global '%s', global limit reached (%d)\n", name, MAXGLOBALS);
    ValFree(&metaval);
  }
}

int VMLoadMem(VM *vm, Compiler *c) {
  // copy string pool
  vm->strcount = c->strcount;
  vm->strpool = calloc(vm->strcount, sizeof(char *));
  for (int i = 0; i < vm->strcount; i++) {
    vm->strpool[i] = strdup(c->strpool[i]);
  }

  // copy function prototypes
  vm->fncount = c->fncount;
  for (int i = 0; i < vm->fncount; i++) {
    FnProto *srcfn = c->fns[i];
    FnProto *destfn = calloc(1, sizeof(FnProto));
    snprintf(destfn->name, sizeof(destfn->name), "%s", srcfn->name);
    snprintf(destfn->file_name, sizeof(destfn->file_name), "%s", srcfn->file_name);
    destfn->id = srcfn->id;
    destfn->paramcount = srcfn->paramcount;
    destfn->localcount = srcfn->localcount;
    if (srcfn->localcount > 0 && srcfn->locals && FnEnsureLocals(destfn, srcfn->localcount)) {
      memcpy(destfn->locals, srcfn->locals, (size_t)srcfn->localcount * sizeof(Local));
    }
    destfn->scopedepth = srcfn->scopedepth;

    destfn->chunk.count = srcfn->chunk.count;
    destfn->chunk.cap = srcfn->chunk.count;
    if (srcfn->chunk.count > 0 && srcfn->chunk.code) {
      destfn->chunk.code = malloc((size_t)srcfn->chunk.count);
      if (destfn->chunk.code) {
        memcpy(destfn->chunk.code, srcfn->chunk.code, (size_t)srcfn->chunk.count);
      }

      if (srcfn->chunk.lines) {
        destfn->chunk.lines = malloc((size_t)srcfn->chunk.count * sizeof(int));
        if (destfn->chunk.lines) {
          memcpy(destfn->chunk.lines, srcfn->chunk.lines,
                 (size_t)srcfn->chunk.count * sizeof(int));
        }
      }

      destfn->chunk.globalcache = malloc((size_t)srcfn->chunk.count * sizeof(int));
      if (destfn->chunk.globalcache) {
        for (int k = 0; k < srcfn->chunk.count; k++)
          destfn->chunk.globalcache[k] = -1;
      }
      destfn->chunk.fieldcache = malloc((size_t)srcfn->chunk.count * sizeof(int));
      if (destfn->chunk.fieldcache) {
        for (int k = 0; k < srcfn->chunk.count; k++)
          destfn->chunk.fieldcache[k] = -1;
      }

      destfn->chunk.loopcounters = calloc((size_t)srcfn->chunk.count, sizeof(int));
      destfn->chunk.executed = calloc((size_t)srcfn->chunk.count, sizeof(uint8_t));
    }

    destfn->isasync = srcfn->isasync;
    destfn->is_simd = srcfn->is_simd;
    destfn->is_adaptive = srcfn->is_adaptive;
    destfn->sec_flags = srcfn->sec_flags;
    destfn->cap_mask = srcfn->cap_mask;
    destfn->has_cap_spec = srcfn->has_cap_spec;
    destfn->is_zkprove = srcfn->is_zkprove;
    destfn->is_dp = srcfn->is_dp;
    destfn->is_ephemeral = srcfn->is_ephemeral;
    destfn->is_realtime = srcfn->is_realtime;
    destfn->realtime_budget = srcfn->realtime_budget;
    destfn->autopar_plan = AksAutoParClonePlan(srcfn->autopar_plan);
    if (srcfn->localcount > 0 && srcfn->locals && FnEnsureLocals(destfn, srcfn->localcount)) {
      for (int p = 0; p < srcfn->localcount; p++) {
        snprintf(destfn->locals[p].name, sizeof(destfn->locals[p].name), "%s", srcfn->locals[p].name);
        destfn->locals[p].slot = srcfn->locals[p].slot;
        snprintf(destfn->locals[p].typename, sizeof(destfn->locals[p].typename), "%s", srcfn->locals[p].typename);
      }
    }

    VMEnsureFnCap(vm, i + 1);
    vm->fns[i] = destfn;
    TranslateToRegister(vm, destfn);
  }

  VMEnsureFnCountCap(vm, c->fncount + 16);
  VMEnsureStructCap(vm, c->structcount);
  vm->structcount = c->structcount;
  for (int i = 0; i < c->structcount; i++) {
    CompilerStruct *srcs = &c->structs[i];
    VMRegisterStruct(vm, srcs->name, srcs->fc, srcs->fnames, srcs->ftypes);
    snprintf(vm->structs[i].name, sizeof(vm->structs[i].name), "%s", srcs->name);
    vm->structs[i].fc = srcs->fc;
    vm->structs[i].fnames = malloc((srcs->fc + 1) * sizeof(char *));
    vm->structs[i].ftypes = malloc((srcs->fc + 1) * sizeof(char *));
    for (int f = 0; f < srcs->fc; f++) {
      vm->structs[i].fnames[f] = strdup(srcs->fnames[f]);
      vm->structs[i].ftypes[f] = strdup(srcs->ftypes[f]);
    }
  }

  VMInjectNatives(vm);
  return 1;
}

