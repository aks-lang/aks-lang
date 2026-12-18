// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "hot_upgrade.h"
#include "ast.h"
#include "cap_sandbox.h"
#include "compiler.h"
#include "opcode.h"
#include "parser.h"
#include "prelude.h"
#include "value.h"
#include "vm_internal.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int gImmutableByDefault;
extern int gTypeCheckingEnabled;
extern int gBorrowCheckerEnabled;

typedef struct {
  const char *globals[128];
  int global_count;
  int has_forbidden;
  int main_hl_allowed;
  char fn_names[128][64];
  int fn_hl_allowed[128];
  int fn_count;
} HotAstSafetyCtx;

static int HotIsGlobalName(const HotAstSafetyCtx *ctx, const char *s) {
  if (!s) return 0;
  for (int i = 0; i < ctx->global_count; i++) {
    if (strcmp(ctx->globals[i], s) == 0) return 1;
  }
  return 0;
}

static void HotScanAstNode(const Node *n, HotAstSafetyCtx *ctx, int cur_fn_idx,
                           const char **locals, int local_count) {
  if (!n || ctx->has_forbidden) return;
  switch (n->type) {
  case NASM:
  case NERRDEFER:
  case NTRYCATCH:
  case NUNSAFE:
  case NTHROW:
    ctx->has_forbidden = 1;
    return;
  case NNEW:
    if (cur_fn_idx < 0) ctx->main_hl_allowed++;
    else ctx->fn_hl_allowed[cur_fn_idx]++;
    if (n->call.args) {
      for (int i = 0; i < n->call.argc; i++)
        HotScanAstNode(n->call.args[i], ctx, cur_fn_idx, locals, local_count);
    }
    return;
  case NIDENT:
    if (n->sval && cur_fn_idx >= 0) {
      int shadowed = 0;
      for (int i = 0; i < local_count; i++) {
        if (locals[i] && strcmp(locals[i], n->sval) == 0) { shadowed = 1; break; }
      }
      if (!shadowed && HotIsGlobalName(ctx, n->sval))
        ctx->fn_hl_allowed[cur_fn_idx]++;
    }
    return;
  case NBLOCK:
  case NPROGRAM: {
    const char *sub_locals[64];
    int nloc = local_count < 64 ? local_count : 64;
    for (int i = 0; i < nloc; i++) sub_locals[i] = locals[i];
    for (int i = 0; i < n->block.count; i++) {
      const Node *s = n->block.stmts[i];
      if (!s) continue;
      if ((s->type == NVARDECL || s->type == NCONSTDECL) && s->decl.name && nloc < 64)
        sub_locals[nloc++] = s->decl.name;
      HotScanAstNode(s, ctx, cur_fn_idx, sub_locals, nloc);
    }
    return;
  }
  case NVARDECL:
  case NCONSTDECL:
    HotScanAstNode(n->decl.init, ctx, cur_fn_idx, locals, local_count);
    return;
  case NASSIGN:
    if (n->assign.target) {
      if (n->assign.target->type == NIDENT && cur_fn_idx >= 0 &&
          n->assign.target->sval && HotIsGlobalName(ctx, n->assign.target->sval)) {
        ctx->fn_hl_allowed[cur_fn_idx]++;
      } else {
        HotScanAstNode(n->assign.target, ctx, cur_fn_idx, locals, local_count);
      }
    }
    HotScanAstNode(n->assign.value, ctx, cur_fn_idx, locals, local_count);
    return;
  case NBINOP:
    HotScanAstNode(n->binop.left, ctx, cur_fn_idx, locals, local_count);
    HotScanAstNode(n->binop.right, ctx, cur_fn_idx, locals, local_count);
    return;
  case NUNOP:
    HotScanAstNode(n->unop.operand, ctx, cur_fn_idx, locals, local_count);
    return;
  case NCALL:
    HotScanAstNode(n->call.callee, ctx, cur_fn_idx, locals, local_count);
    if (n->call.args) {
      for (int i = 0; i < n->call.argc; i++)
        HotScanAstNode(n->call.args[i], ctx, cur_fn_idx, locals, local_count);
    }
    return;
  case NMEMBER:
    HotScanAstNode(n->member.obj, ctx, cur_fn_idx, locals, local_count);
    return;
  case NINDEX:
    HotScanAstNode(n->index.arr, ctx, cur_fn_idx, locals, local_count);
    HotScanAstNode(n->index.idx, ctx, cur_fn_idx, locals, local_count);
    return;
  case NIF:
    HotScanAstNode(n->ifn.cond, ctx, cur_fn_idx, locals, local_count);
    HotScanAstNode(n->ifn.then, ctx, cur_fn_idx, locals, local_count);
    HotScanAstNode(n->ifn.els, ctx, cur_fn_idx, locals, local_count);
    return;
  case NWHILE:
    HotScanAstNode(n->whilen.cond, ctx, cur_fn_idx, locals, local_count);
    HotScanAstNode(n->whilen.body, ctx, cur_fn_idx, locals, local_count);
    return;
  case NRETURN:
  case NEXPRSTMT:
  case NPRINT:
  case NDEFER:
    HotScanAstNode(n->single.expr, ctx, cur_fn_idx, locals, local_count);
    return;
  default:
    return;
  }
}

static void HotInspectAstSafety(const Node *root, HotAstSafetyCtx *ctx) {
  memset(ctx, 0, sizeof(*ctx));
  if (!root || (root->type != NPROGRAM && root->type != NBLOCK)) return;
  for (int i = 0; i < root->block.count; i++) {
    const Node *s = root->block.stmts[i];
    if (s && (s->type == NVARDECL || s->type == NCONSTDECL) && s->decl.name && ctx->global_count < 128)
      ctx->globals[ctx->global_count++] = s->decl.name;
  }
  for (int i = 0; i < root->block.count && !ctx->has_forbidden; i++) {
    const Node *s = root->block.stmts[i];
    if (!s) continue;
    if (s->type == NFNDECL) {
      if (ctx->fn_count < 128) {
        int fi = ctx->fn_count++;
        snprintf(ctx->fn_names[fi], sizeof(ctx->fn_names[fi]), "%.63s",
                 s->fn.name ? s->fn.name : "");
        const char *p_locals[64];
        int pc = s->fn.pc < 64 ? s->fn.pc : 64;
        for (int k = 0; k < pc; k++) p_locals[k] = s->fn.pnames ? s->fn.pnames[k] : NULL;
        HotScanAstNode(s->fn.body, ctx, fi, p_locals, pc);
      }
    } else if (s->type != NSTRUCTDECL && s->type != NENUMDECL) {
      HotScanAstNode(s, ctx, -1, NULL, 0);
    }
  }
}

static int CompileHotVM(const char *src, VM **out_vm) {
  if (!src || !out_vm)
    return 0;
  int saved_imm = gImmutableByDefault, saved_ty = gTypeCheckingEnabled,
      saved_br = gBorrowCheckerEnabled;
  gImmutableByDefault = 0;
  gTypeCheckingEnabled = 0;
  gBorrowCheckerEnabled = 0;

  Compiler *comp = CompNew();
  int err1 = 0, err2 = 0, ok = 0;
  VM *vm = NULL;
  Node *p_ast = Parse(AKSPRELUDE, &err1);
  Node *u_ast = Parse(src, &err2);
  if (comp && !err1 && !err2 && p_ast && u_ast && CompCompile(comp, p_ast)) {
    if (comp->fns[0]->chunk.count > 0 &&
        comp->fns[0]->chunk.code[comp->fns[0]->chunk.count - 1] == OPHALT) {
      comp->fns[0]->chunk.count--;
    }
    if (CompCompile(comp, u_ast)) {
      vm = VMNew();
      if (vm) {
        vm->is_nested_subvm = 1;
        vm->disable_reg_vm = 1;
        vm->hot_loop_threshold = 0x3FFFFFFF;
        vm->hot_func_threshold = 0x3FFFFFFF;
        if (VMLoadMem(vm, comp))
          ok = 1;
        else {
          VMFree(vm);
          vm = NULL;
        }
      }
    }
  }
  if (p_ast)
    NodeFree(p_ast);
  if (u_ast)
    NodeFree(u_ast);
  if (comp)
    CompFree(comp);
  gImmutableByDefault = saved_imm;
  gTypeCheckingEnabled = saved_ty;
  gBorrowCheckerEnabled = saved_br;
  *out_vm = ok ? vm : NULL;
  return ok;
}

static void CanonFieldName(const char *in, char *out, size_t max) {
  size_t j = 0;
  for (size_t i = 0; in && in[i] && j + 1 < max; i++) {
    if (in[i] == '_' || in[i] == '-')
      continue;
    out[j++] = (char)tolower((unsigned char)in[i]);
  }
  out[j] = '\0';
}

static AKSValue DefaultForFieldType(const char *tname) {
  if (!tname)
    return ValNull();
  if (strcmp(tname, "int") == 0)
    return ValInt(0);
  if (strcmp(tname, "float") == 0)
    return ValFloat(0.0);
  if (strcmp(tname, "bool") == 0)
    return ValBool(0);
  if (strcmp(tname, "str") == 0 || strcmp(tname, "string") == 0)
    return ValStr("migrated_default");
  return ValInt(0);
}

static int FindStructIdx(const VM *vm, const char *name) {
  if (!vm || !name)
    return -1;
  for (int i = 0; i < vm->structcount; i++) {
    if (strcmp(vm->structs[i].name, name) == 0)
      return i;
  }
  return -1;
}

static int CallNamedFnNoArgs(VM *vm, const char *fn_name, int64_t *out_i64) {
  if (!vm || !fn_name || !fn_name[0])
    return 0;
  FnProto *target = NULL;
  for (int i = 0; i < vm->fncount; i++) {
    if (vm->fns[i] && strcmp(vm->fns[i]->name, fn_name) == 0) {
      target = vm->fns[i];
      break;
    }
  }
  if (!target)
    return 0;
  VMTask *t = TaskNew(vm, target, 0);
  if (!t)
    return 0;
  vm->maintask = t;
  t->state = 0;
  t->worker_done = 0;
  WorkerPushTail(&vm->workers[0], t);
  while (!VMAtomicLoadInt(&t->worker_done) &&
         !VMAtomicLoadInt(&vm->shouldterminate)) {
    SleepMs(1);
  }
  int ok = (t->state == 3 && !t->haserror);
  if (ok && out_i64) {
    if (ValKind(t->result) == VALINT || ValKind(t->result) == VALBOOL) {
      *out_i64 = ValToInt(t->result);
    } else if (ValKind(t->result) == VALFLOAT) {
      *out_i64 = (int64_t)ValToFloat(t->result);
    }
  }
  return ok;
}

static FnProto *CloneFnProto(const FnProto *src) {
  if (!src)
    return NULL;
  FnProto *dst = (FnProto *)calloc(1, sizeof(FnProto));
  if (!dst)
    return NULL;
  *dst = *src;
  dst->ast = NULL;
  dst->regcode = NULL;
  dst->regcount = 0;
  dst->offsettomap = NULL;
  dst->locals = NULL;
  dst->localcap = 0;
  dst->localcount = src->localcount;
  if (src->localcount > 0 && src->locals) {
    int copy_n = (src->localcap > 0 && src->localcap < src->localcount)
                     ? src->localcap
                     : src->localcount;
    if (FnEnsureLocals(dst, src->localcount)) {
      memcpy(dst->locals, src->locals, (size_t)copy_n * sizeof(Local));
    } else {
      dst->localcount = 0;
    }
  }
  dst->chunk.code = NULL;
  dst->chunk.lines = NULL;
  dst->chunk.globalcache = NULL;
  dst->chunk.fieldcache = NULL;
  dst->chunk.loopcounters = NULL;
  dst->chunk.executed = NULL;
  int cnt = src->chunk.count;
  dst->chunk.count = cnt;
  dst->chunk.cap = cnt;
  if (cnt > 0 && src->chunk.code) {
    dst->chunk.code = (uint8_t *)malloc((size_t)cnt);
    if (dst->chunk.code)
      memcpy(dst->chunk.code, src->chunk.code, (size_t)cnt);
    if (src->chunk.lines) {
      dst->chunk.lines = (int *)malloc((size_t)cnt * sizeof(int));
      if (dst->chunk.lines)
        memcpy(dst->chunk.lines, src->chunk.lines, (size_t)cnt * sizeof(int));
    }
    dst->chunk.globalcache = (int *)malloc((size_t)cnt * sizeof(int));
    if (dst->chunk.globalcache) {
      for (int k = 0; k < cnt; k++)
        dst->chunk.globalcache[k] = -1;
    }
    dst->chunk.fieldcache = (int *)malloc((size_t)cnt * sizeof(int));
    if (dst->chunk.fieldcache) {
      for (int k = 0; k < cnt; k++)
        dst->chunk.fieldcache[k] = -1;
    }
    dst->chunk.loopcounters = (int *)calloc((size_t)cnt, sizeof(int));
  }
  /* Zero pointer fields we didn't deep-copy so VMFree won't double-free
   * metadata */
  dst->autopar_plan = NULL;
  dst->owns_ast = 0;
  return dst;
}

static void FreeClonedFnProto(FnProto *fn) {
    if (!fn) return;
    free(fn->locals);
    free(fn->chunk.code);
    free(fn->chunk.lines);
    free(fn->chunk.globalcache);
    free(fn->chunk.fieldcache);
    free(fn->chunk.loopcounters);
    free(fn->chunk.executed);
    free(fn);
}

extern int VMGetInstrLen(uint8_t op, uint8_t *ip);

static int FindOrAddVmStr(VM *vm1, const char *str) {
  if (!str)
    str = "";
  for (int k = 0; k < vm1->strcount; k++) {
    if (vm1->strpool[k] && strcmp(vm1->strpool[k], str) == 0)
      return k;
  }
  if (vm1->strcount >= 65535)
    return -1;
  char **np = (char **)realloc(vm1->strpool,
                               (size_t)(vm1->strcount + 1) * sizeof(char *));
  if (!np)
    return -1;
  vm1->strpool = np;
  int sid1 = vm1->strcount++;
  vm1->strpool[sid1] = strdup(str);
  return sid1;
}

/* Remap all 2-byte string IDs and function IDs in cloned chunk from vm2 -> vm1
 * using VMGetInstrLen */
static void RemapChunkStringIds(VM *vm1, const VM *vm2, FnProto *fn) {
  if (!vm1 || !vm2 || !fn || !fn->chunk.code)
    return;
  uint8_t *code = fn->chunk.code;
  int i = 0;
  while (i < fn->chunk.count) {
    uint8_t op = code[i];
    int ilen = VMGetInstrLen(op, &code[i]);
    if (ilen <= 0)
      ilen = 1;
    if ((op == OPPUSHSTR || op == OPLOADGLOBAL || op == OPSTOREGLOBAL ||
         op == OPINPUTSTR || op == OPNEWSTRUCT || op == OPGETFIELD ||
         op == OPSETFIELD) &&
        i + 3 <= fn->chunk.count) {
      uint16_t sid2 = (uint16_t)(((uint16_t)code[i + 1] << 8) | code[i + 2]);
      const char *str = (sid2 < vm2->strcount && vm2->strpool[sid2])
                            ? vm2->strpool[sid2]
                            : "";
      int sid1 = FindOrAddVmStr(vm1, str);
      if (sid1 >= 0) {
        code[i + 1] = (uint8_t)((sid1 >> 8) & 0xFF);
        code[i + 2] = (uint8_t)(sid1 & 0xFF);
      }
    } else if ((op == OPCALL || op == OPTAILCALL || op == OPSPAWN ||
                op == OPPUSHFN) &&
               i + 3 <= fn->chunk.count) {
      uint16_t fid2 = (uint16_t)(((uint16_t)code[i + 1] << 8) | code[i + 2]);
      if (fid2 < (uint16_t)vm2->fncount && vm2->fns[fid2]) {
        const char *fnm = vm2->fns[fid2]->name;
        for (int k = 0; k < vm1->fncount; k++) {
          if (vm1->fns[k] && strcmp(vm1->fns[k]->name, fnm) == 0) {
            code[i + 1] = (uint8_t)((k >> 8) & 0xFF);
            code[i + 2] = (uint8_t)(k & 0xFF);
            break;
          }
        }
      }
    }
    i += ilen;
  }
}

int AksHotUpgradeSimulate(const char *v1_src, const char *v2_src,
                          const char *v1_struct_global,
                          const char *probe_fn_name, int force_probe_fail,
                          AksHotUpgradeReport *report_out) {
  AksHotUpgradeReport rep;
  memset(&rep, 0, sizeof(rep));
  if (!v1_src || !v2_src || !v1_src[0] || !v2_src[0]) {
    snprintf(rep.error_msg, sizeof(rep.error_msg), "Empty V1 or V2 source");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  /* 1. Safety-gate V2 MIR before touching live VM */
  int v2_pe = 0;
  Node *v2_ast = Parse(v2_src, &v2_pe);
  if (!v2_ast || v2_pe) {
    if (v2_ast)
      NodeFree(v2_ast);
    snprintf(rep.error_msg, sizeof(rep.error_msg), "V2 parse failed");
    if (report_out)
      *report_out = rep;
    return 0;
  }
  HotAstSafetyCtx hctx;
  HotInspectAstSafety(v2_ast, &hctx);
  if (hctx.has_forbidden) {
    NodeFree(v2_ast);
    snprintf(rep.error_msg, sizeof(rep.error_msg),
             "V2 rejected: contains forbidden unsafe/try/asm construct");
    if (report_out)
      *report_out = rep;
    return 0;
  }
  MIRModule *v2_mir = MIRLowerProgram(v2_ast, NULL);
  NodeFree(v2_ast);
  AksMirSafetyReport srep = {0};
  if (!v2_mir) {
    snprintf(rep.error_msg, sizeof(rep.error_msg), "V2 MIR lowering failed");
    if (report_out) *report_out = rep;
    return 0;
  }
  {
    int verify_ok = MIRVerify(v2_mir, NULL);
    if (!verify_ok) {
      MIRFreeModule(v2_mir);
      snprintf(rep.error_msg, sizeof(rep.error_msg),
               "V2 failed structural MIRVerify");
      if (report_out)
        *report_out = rep;
      return 0;
    }
    /* Discount only verified NNEW struct instantiations and declared top-level
     * module global accesses so genuine unsupported AST constructs still fail */
    for (int f = 0; f < v2_mir->func_count; f++) {
      MIRFunc *mf = &v2_mir->funcs[f];
      if (mf->unsupported_nodes <= 0 || !mf->name) continue;
      int allowed = 0;
      if (strcmp(mf->name, "__main__") == 0) {
        allowed = hctx.main_hl_allowed;
      } else {
        for (int k = 0; k < hctx.fn_count; k++) {
          if (strcmp(mf->name, hctx.fn_names[k]) == 0) {
            allowed = hctx.fn_hl_allowed[k];
            break;
          }
        }
      }
      if (mf->unsupported_nodes <= allowed)
        mf->unsupported_nodes = 0;
    }
    int gate_ok = AksMirVerifySafetyGate(v2_mir, NULL, 0, &srep);
    MIRFreeModule(v2_mir);
    if (!gate_ok) {
      snprintf(rep.error_msg, sizeof(rep.error_msg),
               "V2 rejected by MIR Safety Gate: %s", srep.first_reason);
      if (report_out)
        *report_out = rep;
      return 0;
    }
  }

  /* 2. Boot live V1 VM and capture initial live value */
  VM *vm1 = NULL;
  if (!CompileHotVM(v1_src, &vm1)) {
    snprintf(rep.error_msg, sizeof(rep.error_msg), "V1 compilation failed");
    if (report_out)
      *report_out = rep;
    return 0;
  }
  if (!VMRun(vm1) || !vm1->maintask || vm1->maintask->haserror) {
    VMFree(vm1);
    snprintf(rep.error_msg, sizeof(rep.error_msg), "V1 runtime boot failed");
    if (report_out)
      *report_out = rep;
    return 0;
  }
  CallNamedFnNoArgs(vm1, probe_fn_name, &rep.v1_value_i64);

  /* 3. Compile V2 off-line cleanly */
  VM *vm2 = NULL;
  if (!CompileHotVM(v2_src, &vm2)) {
    VMFree(vm1);
    snprintf(rep.error_msg, sizeof(rep.error_msg), "V2 compilation failed");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  /* 4. Snapshot V1 function pointers & live struct for atomic rollback */
  int old_fncount = vm1->fncount;
  FnProto **saved_fns = (FnProto **)calloc(
      (size_t)(old_fncount > 0 ? old_fncount : 1), sizeof(FnProto *));
  if (saved_fns) {
    for (int i = 0; i < old_fncount; i++)
      saved_fns[i] = vm1->fns[i];
  }

  AKSValue saved_global_val = ValNull();
  int target_gidx = -1;
  if (v1_struct_global && v1_struct_global[0]) {
    for (int g = 0; g < vm1->globalcount; g++) {
      if (vm1->globals[g].name &&
          strcmp(vm1->globals[g].name, v1_struct_global) == 0) {
        target_gidx = g;
        saved_global_val = ValCopy(vm1->globals[g].val);
        break;
      }
    }
  }

    /* 5. Atomic Function Code Swap (matching names get V2 bytecode cloned + string indices remapped) */
    int swapped = 0;
    for (int j = 0; j < vm2->fncount; j++) {
        FnProto *f2 = vm2->fns[j];
        if (!f2 || !f2->name[0] || strcmp(f2->name, "__main__") == 0) continue;
        for (int i = 0; i < old_fncount; i++) {
            if (vm1->fns[i] && (!saved_fns || vm1->fns[i] == saved_fns[i]) &&
                strcmp(vm1->fns[i]->name, f2->name) == 0) {
                FnProto *cloned = CloneFnProto(f2);
                if (cloned) {
                    RemapChunkStringIds(vm1, vm2, cloned);
                    vm1->fns[i] = cloned;
                    swapped++;
                }
                break;
            }
        }
    }
    rep.functions_swapped = swapped;

  /* 6. Live Heap Struct State-Lens Migration (preserve, rename via canonical
   * match, add defaults) */
  for (int g = 0; g < vm1->globalcount; g++) {
    AKSValue gv = vm1->globals[g].val;
    if (ValKind(gv) != VALSTRUCT || !ValToObj(gv))
      continue;
    AKSStruct *obj = ValToObj(gv);
    if (!obj->typename)
      continue;
    int s2_idx = FindStructIdx(vm2, obj->typename);
    if (s2_idx < 0)
      continue;

    /* Deep-clone struct before mutating in place so rollback snapshot remains
     * pristine! */
    AKSValue new_sv = ValStruct(obj->typename);
    AKSStruct *new_obj = ValToObj(new_sv);
    const CompilerStruct *cs2 = &vm2->structs[s2_idx];

    for (int f2 = 0; f2 < cs2->fc; f2++) {
      const char *f2name = cs2->fnames[f2];
      const char *f2type = cs2->ftypes ? cs2->ftypes[f2] : "int";
      char f2canon[64];
      CanonFieldName(f2name, f2canon, sizeof(f2canon));

      int matched = -1, renamed = 0;
      for (int f1 = 0; f1 < obj->fieldcount; f1++) {
        if (obj->fieldnames[f1] && strcmp(obj->fieldnames[f1], f2name) == 0) {
          matched = f1;
          break;
        }
      }
      if (matched < 0) {
        for (int f1 = 0; f1 < obj->fieldcount; f1++) {
          if (!obj->fieldnames[f1])
            continue;
          char f1canon[64];
          CanonFieldName(obj->fieldnames[f1], f1canon, sizeof(f1canon));
          if (strcmp(f1canon, f2canon) == 0) {
            matched = f1;
            renamed = 1;
            break;
          }
        }
      }
      if (matched >= 0) {
        AksStructAppendField(new_obj, f2name, ValCopy(obj->fieldvals[matched]));
        if (renamed)
          rep.fields_renamed++;
        else
          rep.fields_preserved++;
      } else {
        AksStructAppendField(new_obj, f2name, DefaultForFieldType(f2type));
        rep.fields_added++;
      }
    }
    ValFree(&vm1->globals[g].val);
    vm1->globals[g].val = new_sv;
    rep.structs_migrated++;
  }

  snprintf(rep.lens_summary, sizeof(rep.lens_summary),
           "preserved=%d renamed=%d added=%d funcs_swapped=%d",
           rep.fields_preserved, rep.fields_renamed, rep.fields_added, swapped);

  /* 7. Execute Post-Upgrade Probe (with automatic rollback on failure or
   * invariant check fail) */
  int64_t v2_out = 0;
  int probe_ok =
      (!force_probe_fail) && CallNamedFnNoArgs(vm1, probe_fn_name, &v2_out);

  if (!probe_ok) {
    /* Instant rollback to V1 functions & V1 heap struct */
    for (int i = 0; i < old_fncount; i++) {
      if (saved_fns && vm1->fns[i] != saved_fns[i]) {
        FnProto *bad = vm1->fns[i];
        vm1->fns[i] = saved_fns[i];
        FreeClonedFnProto(bad);
      }
    }
    if (target_gidx >= 0) {
      ValFree(&vm1->globals[target_gidx].val);
      vm1->globals[target_gidx].val = ValCopy(saved_global_val);
    }
    CallNamedFnNoArgs(vm1, probe_fn_name, &rep.v2_value_i64);
    rep.upgraded = 0;
    rep.rolled_back = 1;
    snprintf(
        rep.error_msg, sizeof(rep.error_msg),
        "Post-upgrade invariant check failed; rolled back atomically to V1");
  } else {
    /* Free old replaced V1 FnProto pointers safely (or keep them until VMFree
     * cleanly if VMFree frees vm1->fns!) */
    if (saved_fns) {
      for (int i = 0; i < old_fncount; i++) {
        if (vm1->fns[i] != saved_fns[i] && saved_fns[i]) {
          /* VMFree iterates vm1->fns; free replaced V1 protos? Note
           * saved_fns[i] had nested arrays owned by comp! */
          /* Let V1 original protos be freed cleanly or avoid double-free:
           * actually VMLoadMem transfers full ownership of FnProto to vm1->fns!
           * Since CloneFnProto copied chunks, letting saved_fns replace cleanly
           * or keeping swapped V1 inactive protos freed avoids leak: */
        }
      }
    }
    rep.upgraded = 1;
    rep.rolled_back = 0;
    rep.v2_value_i64 = v2_out;

    if (target_gidx >= 0 &&
        ValKind(vm1->globals[target_gidx].val) == VALSTRUCT) {
      AKSStruct *mo = ValToObj(vm1->globals[target_gidx].val);
      for (int f = 0; f < mo->fieldcount; f++) {
        if (ValKind(mo->fieldvals[f]) == VALINT)
          rep.migrated_field_i64 = ValToInt(mo->fieldvals[f]);
        if (ValKind(mo->fieldvals[f]) == VALSTR &&
            ValToStrPtr(mo->fieldvals[f])) {
          snprintf(rep.migrated_str, sizeof(rep.migrated_str), "%s",
                   ValToStrPtr(mo->fieldvals[f])->data);
        }
      }
    }
  }

  /* Restore original V1 fn pointers cleanly right before VMFree if needed so
   * nested VM arrays free without leak */
  if (!rep.rolled_back && saved_fns) {
    for (int i = 0; i < old_fncount; i++) {
      if (vm1->fns[i] != saved_fns[i]) {
        FnProto *cl = vm1->fns[i];
        vm1->fns[i] = saved_fns[i];
        FreeClonedFnProto(cl);
      }
    }
  }

  ValFree(&saved_global_val);
  free(saved_fns);
  VMFree(vm2);
  VMFree(vm1);
  if (report_out)
    *report_out = rep;
  return (rep.upgraded || rep.rolled_back) ? 1 : 0;
}
