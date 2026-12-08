// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "vm_internal.h"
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
  FILE *file = fopen(path, "rb");
  if (!file) {
    perror("Error opening bytecode file");
    return 0;
  }

  // read bytecode header
  uint32_t magic;
  uint16_t version;
  uint16_t flags;
  uint32_t fncount;
  uint32_t strcount;

  if (fread(&magic, 4, 1, file) != 1 || fread(&version, 2, 1, file) != 1 ||
      fread(&flags, 2, 1, file) != 1 || fread(&fncount, 4, 1, file) != 1 ||
      fread(&strcount, 4, 1, file) != 1) {
    fprintf(stderr, "Error: failed to read bytecode header in file %s\n", path);
    fclose(file);
    return 0;
  }

  if (magic == 0x42534B41) {
    /* File has AKSBCA01 cache header; seek past it to read bytecode payload */
    fseek(file, sizeof(BcaHeader), SEEK_SET);
    if (fread(&magic, 4, 1, file) != 1 || fread(&version, 2, 1, file) != 1 ||
        fread(&flags, 2, 1, file) != 1 || fread(&fncount, 4, 1, file) != 1 ||
        fread(&strcount, 4, 1, file) != 1) {
      fprintf(stderr, "Error: failed to read bytecode header in cached file %s\n", path);
      fclose(file);
      return 0;
    }
  }

  if (magic != AKSMAGIC) {
    fprintf(stderr,
            "Error: invalid magic number: expected 0x%08X, got 0x%08X\n",
            AKSMAGIC, magic);
    fclose(file);
    return 0;
  }

  if (version != AKSVERSION) {
    fprintf(stderr, "Error: version mismatch: expected %d, got %d\n",
            AKSVERSION, version);
    fclose(file);
    return 0;
  }

  // load string pool
  vm->strcount = (int)strcount;
  vm->strpool = calloc(strcount, sizeof(char *));
  for (uint32_t i = 0; i < strcount; i++) {
    uint32_t len;
    if (fread(&len, 4, 1, file) != 1) {
      fprintf(stderr, "Error: failed to read string length\n");
      fclose(file);
      return 0;
    }
    char *str = malloc(len + 1);
    if (fread(str, 1, len, file) != len) {
      fprintf(stderr, "Error: failed to read string content\n");
      free(str);
      fclose(file);
      return 0;
    }
    str[len] = '\0';
    vm->strpool[i] = str;
  }

  // load function chunks
  vm->fncount = (int)fncount;
  for (uint32_t i = 0; i < fncount; i++) {
    uint32_t namelen;
    if (fread(&namelen, 4, 1, file) != 1) {
      fprintf(stderr, "Error: failed to read function name length\n");
      fclose(file);
      return 0;
    }
    char *fnname = malloc(namelen + 1);
    if (fread(fnname, 1, namelen, file) != namelen) {
      fprintf(stderr, "Error: failed to read function name\n");
      free(fnname);
      fclose(file);
      return 0;
    }
    fnname[namelen] = '\0';

    uint32_t paramcount;
    if (fread(&paramcount, 4, 1, file) != 1) {
      fprintf(stderr, "Error: failed to read parameter count\n");
      free(fnname);
      fclose(file);
      return 0;
    }

    uint32_t localcount;
    if (fread(&localcount, 4, 1, file) != 1) {
      fprintf(stderr, "Error: failed to read local count\n");
      free(fnname);
      fclose(file);
      return 0;
    }

    uint32_t codesize;
    if (fread(&codesize, 4, 1, file) != 1) {
      fprintf(stderr, "Error: failed to read code size\n");
      free(fnname);
      fclose(file);
      return 0;
    }

    uint8_t *code = malloc(codesize);
    if (fread(code, 1, codesize, file) != codesize) {
      fprintf(stderr, "Error: failed to read code bytecode\n");
      free(fnname);
      free(code);
      fclose(file);
      return 0;
    }

    FnProto *fn = calloc(1, sizeof(FnProto));
    strncpy(fn->name, fnname, 127);
    free(fnname);
    fn->id = (int)i;
    fn->paramcount = (int)paramcount;
    fn->localcount = (int)localcount;
    FnEnsureLocals(fn, (int)(localcount > paramcount ? localcount : paramcount));
    fn->chunk.code = code;
    fn->chunk.count = (int)codesize;
    fn->chunk.cap = (int)codesize;
    fn->chunk.lines =
        calloc(codesize, sizeof(int)); // zero-fill line metadata for now
    fn->chunk.globalcache = malloc(codesize * sizeof(int));
    for (int k = 0; k < (int)codesize; k++)
      fn->chunk.globalcache[k] = -1;
    fn->chunk.fieldcache = malloc(codesize * sizeof(int));
    for (int k = 0; k < (int)codesize; k++)
      fn->chunk.fieldcache[k] = -1;
    fn->chunk.loopcounters = calloc(codesize, sizeof(int));

    uint8_t isasync = 0;
    if (fread(&isasync, 1, 1, file) != 1) {
      fprintf(stderr, "Error: failed to read isasync\n");
      free(code);
      fclose(file);
      return 0;
    }
    fn->isasync = (int)isasync;

    for (int p = 0; p < (int)paramcount; p++) {
      uint32_t plen = 0;
      if (fread(&plen, 4, 1, file) != 1) {
        fprintf(stderr, "Error: failed to read parameter name length\n");
        free(code);
        fclose(file);
        return 0;
      }
      char *pname = malloc(plen + 1);
      if (fread(pname, 1, plen, file) != plen) {
        fprintf(stderr, "Error: failed to read parameter name\n");
        free(pname);
        free(code);
        fclose(file);
        return 0;
      }
      pname[plen] = '\0';
      if (fn->locals) {
        strncpy(fn->locals[p].name, pname, 127);
        fn->locals[p].slot = p;
      }
      free(pname);
    }

    uint32_t flen = 0;
    if (fread(&flen, 4, 1, file) != 1) {
      fprintf(stderr, "Error: failed to read file_name length\n");
      free(code);
      free(fn->locals); free(fn);
      fclose(file);
      return 0;
    }
    if (flen > 0) {
      char *fname = malloc(flen + 1);
      if (fread(fname, 1, flen, file) != flen) {
        fprintf(stderr, "Error: failed to read file_name\n");
        free(fname);
        free(code);
        free(fn->locals); free(fn);
        fclose(file);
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
      free(fn->chunk.lines); // free the calloced dummy lines array
      fn->chunk.lines = malloc(codesize * sizeof(int));
      if (fread(fn->chunk.lines, sizeof(int), codesize, file) != codesize) {
        fprintf(stderr, "Error: failed to read lines array\n");
        free(code);
        free(fn->locals); free(fn);
        fclose(file);
        return 0;
      }
    }

    VMEnsureFnCap(vm, (int)i + 1);
    vm->fns[i] = fn;
    TranslateToRegister(vm, fn);
  }

  uint32_t structcount = 0;
  if (fread(&structcount, 4, 1, file) == 1) {
    for (uint32_t i = 0; i < structcount; i++) {
      uint32_t namelen = 0;
      if (fread(&namelen, 4, 1, file) != 1)
        break;
      char *sname = malloc(namelen + 1);
      if (fread(sname, 1, namelen, file) != namelen) {
        free(sname);
        break;
      }
      sname[namelen] = '\0';

      uint32_t fc = 0;
      if (fread(&fc, 4, 1, file) != 1) {
        free(sname);
        break;
      }

      char **fnames = malloc(fc * sizeof(char *));
      char **ftypes = malloc(fc * sizeof(char *));
      int success = 1;
      for (uint32_t j = 0; j < fc; j++) {
        uint32_t fnlen = 0;
        if (fread(&fnlen, 4, 1, file) != 1) {
          success = 0;
          break;
        }
        fnames[j] = malloc(fnlen + 1);
        if (fread(fnames[j], 1, fnlen, file) != fnlen) {
          free(fnames[j]);
          success = 0;
          break;
        }
        fnames[j][fnlen] = '\0';

        uint32_t ftlen = 0;
        if (fread(&ftlen, 4, 1, file) != 1) {
          success = 0;
          break;
        }
        ftypes[j] = malloc(ftlen + 1);
        if (fread(ftypes[j], 1, ftlen, file) != ftlen) {
          free(ftypes[j]);
          success = 0;
          break;
        }
        ftypes[j][ftlen] = '\0';
      }

      uint32_t ic = 0;
      if (fread(&ic, 4, 1, file) != 1) {
        success = 0;
      }
      for (uint32_t j = 0; j < ic; j++) {
        uint32_t inlen = 0;
        if (fread(&inlen, 4, 1, file) != 1) {
          success = 0;
          break;
        }
        char *iname = malloc(inlen + 1);
        if (fread(iname, 1, inlen, file) != inlen) {
          free(iname);
          success = 0;
          break;
        }
        free(iname);
      }

      if (success) {
        VMRegisterStruct(vm, sname, (int)fc, fnames, ftypes);
      }

      for (uint32_t j = 0; j < fc; j++) {
        free(fnames[j]);
        free(ftypes[j]);
      }
      free(fnames);
      free(ftypes);
      free(sname);
    }
  }

  fclose(file);
  VMInjectNatives(vm);
  return 1;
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

int VMLoadBuffer(VM *vm, const uint8_t *buffer, size_t size) {
  buf_reader_t r = {buffer, size, 0};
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

  if (magic == 0x42534B41 && size >= sizeof(BcaHeader) + 16) {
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

  // load string pool
  vm->strcount = (int)strcount;
  vm->strpool = calloc(strcount, sizeof(char *));
  for (uint32_t i = 0; i < strcount; i++) {
    uint32_t len;
    if (!BufRead(&r, &len, 4)) {
      fprintf(stderr, "Error: failed to read string length from buffer\n");
      return 0;
    }
    char *str = malloc(len + 1);
    if (!BufRead(&r, str, len)) {
      fprintf(stderr, "Error: failed to read string content from buffer\n");
      free(str);
      return 0;
    }
    str[len] = '\0';
    vm->strpool[i] = str;
  }

  // load function chunks
  vm->fncount = (int)fncount;
  for (uint32_t i = 0; i < fncount; i++) {
    uint32_t namelen;
    if (!BufRead(&r, &namelen, 4)) {
      fprintf(stderr,
              "Error: failed to read function name length from buffer\n");
      return 0;
    }
    char *fnname = malloc(namelen + 1);
    if (!BufRead(&r, fnname, namelen)) {
      fprintf(stderr, "Error: failed to read function name from buffer\n");
      free(fnname);
      return 0;
    }
    fnname[namelen] = '\0';

    uint32_t paramcount;
    if (!BufRead(&r, &paramcount, 4)) {
      fprintf(stderr, "Error: failed to read parameter count from buffer\n");
      free(fnname);
      return 0;
    }

    uint32_t localcount;
    if (!BufRead(&r, &localcount, 4)) {
      fprintf(stderr, "Error: failed to read local count from buffer\n");
      free(fnname);
      return 0;
    }

    uint32_t codesize;
    if (!BufRead(&r, &codesize, 4)) {
      fprintf(stderr, "Error: failed to read code size from buffer\n");
      free(fnname);
      return 0;
    }

    uint8_t *code = malloc(codesize);
    if (!BufRead(&r, code, codesize)) {
      fprintf(stderr, "Error: failed to read code bytecode from buffer\n");
      free(fnname);
      free(code);
      return 0;
    }

    FnProto *fn = calloc(1, sizeof(FnProto));
    strncpy(fn->name, fnname, 127);
    free(fnname);
    fn->id = (int)i;
    fn->paramcount = (int)paramcount;
    fn->localcount = (int)localcount;
    FnEnsureLocals(fn, (int)(localcount > paramcount ? localcount : paramcount));
    fn->chunk.code = code;
    fn->chunk.count = (int)codesize;
    fn->chunk.cap = (int)codesize;
    fn->chunk.lines = calloc(codesize, sizeof(int));
    fn->chunk.globalcache = malloc(codesize * sizeof(int));
    for (int k = 0; k < (int)codesize; k++)
      fn->chunk.globalcache[k] = -1;
    fn->chunk.fieldcache = malloc(codesize * sizeof(int));
    for (int k = 0; k < (int)codesize; k++)
      fn->chunk.fieldcache[k] = -1;
    fn->chunk.loopcounters = calloc(codesize, sizeof(int));

    uint8_t isasync = 0;
    if (!BufRead(&r, &isasync, 1)) {
      fprintf(stderr, "Error: failed to read isasync from buffer\n");
      free(code);
      free(fn->locals); free(fn);
      return 0;
    }
    fn->isasync = (int)isasync;

    for (int p = 0; p < (int)paramcount; p++) {
      uint32_t plen = 0;
      if (!BufRead(&r, &plen, 4)) {
        fprintf(stderr,
                "Error: failed to read parameter name length from buffer\n");
        free(code);
        free(fn->locals); free(fn);
        return 0;
      }
      char *pname = malloc(plen + 1);
      if (!BufRead(&r, pname, plen)) {
        fprintf(stderr, "Error: failed to read parameter name from buffer\n");
        free(pname);
        free(code);
        free(fn->locals); free(fn);
        return 0;
      }
      pname[plen] = '\0';
      if (fn->locals) {
        strncpy(fn->locals[p].name, pname, 127);
        fn->locals[p].slot = p;
      }
      free(pname);
    }

    uint32_t flen = 0;
    if (!BufRead(&r, &flen, 4)) {
      fprintf(stderr, "Error: failed to read file_name length from buffer\n");
      free(code);
      free(fn->locals); free(fn);
      return 0;
    }
    if (flen > 0) {
      char *fname = malloc(flen + 1);
      if (!BufRead(&r, fname, flen)) {
        fprintf(stderr, "Error: failed to read file_name from buffer\n");
        free(fname);
        free(code);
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
      free(fn->chunk.lines); // free the calloced dummy lines array
      fn->chunk.lines = malloc(codesize * sizeof(int));
      if (!BufRead(&r, fn->chunk.lines, codesize * sizeof(int))) {
        fprintf(stderr, "Error: failed to read lines array from buffer\n");
        free(code);
        free(fn->locals); free(fn);
        return 0;
      }
    }

    VMEnsureFnCap(vm, (int)i + 1);
    vm->fns[i] = fn;
    TranslateToRegister(vm, fn);
  }

  uint32_t structcount = 0;
  if (BufRead(&r, &structcount, 4)) {
    for (uint32_t i = 0; i < structcount; i++) {
      uint32_t namelen = 0;
      if (!BufRead(&r, &namelen, 4))
        break;
      char *sname = malloc(namelen + 1);
      if (!BufRead(&r, sname, namelen)) {
        free(sname);
        break;
      }
      sname[namelen] = '\0';

      uint32_t fc = 0;
      if (!BufRead(&r, &fc, 4)) {
        free(sname);
        break;
      }

      char **fnames = malloc(fc * sizeof(char *));
      char **ftypes = malloc(fc * sizeof(char *));
      int success = 1;
      for (uint32_t j = 0; j < fc; j++) {
        uint32_t fnlen = 0;
        if (!BufRead(&r, &fnlen, 4)) {
          success = 0;
          break;
        }
        fnames[j] = malloc(fnlen + 1);
        if (!BufRead(&r, fnames[j], fnlen)) {
          free(fnames[j]);
          success = 0;
          break;
        }
        fnames[j][fnlen] = '\0';

        uint32_t ftlen = 0;
        if (!BufRead(&r, &ftlen, 4)) {
          success = 0;
          break;
        }
        ftypes[j] = malloc(ftlen + 1);
        if (!BufRead(&r, ftypes[j], ftlen)) {
          free(ftypes[j]);
          success = 0;
          break;
        }
        ftypes[j][ftlen] = '\0';
      }

      uint32_t ic = 0;
      if (!BufRead(&r, &ic, 4)) {
        success = 0;
      }
      for (uint32_t j = 0; j < ic; j++) {
        uint32_t inlen = 0;
        if (!BufRead(&r, &inlen, 4)) {
          success = 0;
          break;
        }
        char *iname = malloc(inlen + 1);
        if (!BufRead(&r, iname, inlen)) {
          free(iname);
          success = 0;
          break;
        }
        free(iname);
      }

      if (success) {
        VMRegisterStruct(vm, sname, (int)fc, fnames, ftypes);
      }

      for (uint32_t j = 0; j < fc; j++) {
        free(fnames[j]);
        free(ftypes[j]);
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

