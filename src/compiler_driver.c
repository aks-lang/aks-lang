// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "value.h"
#include "compiler.h"
#include "ast.h"
#include "opcode.h"
#include "parser.h"
#include "vm.h"
#include "pkg.h"
#include "bind.h"
#include "diagnostic.h"
#include "compiler_internal.h"
#include "aksmir.h"
#include "shapes.h"
#include "effects.h"
#include "verifier.h"
#include "reflect.h"
#include "mir_autopar.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
void CompPreregisterFns(Compiler *c, Node *n) {
    if (!n) return;
    if (n->type == NPROGRAM || n->type == NBLOCK) {
        for (int i = 0; i < n->block.count; i++) {
            CompPreregisterFns(c, n->block.stmts[i]);
        }
    } else if (n->type == NMODULE) {
        CompilerAddModule(c, n->single.var, c->currentfilepath, n->single.expr);
        char saved_ns[512];
        CompSafeCopy(saved_ns, sizeof(saved_ns), c->current_namespace);
        CompAppendNs(c->current_namespace, sizeof(c->current_namespace), n->single.var);
        if (n->single.expr) CompPreregisterFns(c, n->single.expr);
        CompSafeCopy(c->current_namespace, sizeof(c->current_namespace), saved_ns);
    } else if (n->type == NFNDECL) {
        int found = -1;
        char *mangled = CompMangleName(c, n->fn.name);
        const char *fn_reg_name = mangled ? mangled : n->fn.name;
        for (int i = 0; i < c->fncount; i++) {
            if (strcmp(c->fns[i]->name, fn_reg_name) == 0) {
                found = i;
                break;
            }
        }
        FnProto *fn = NULL;
        if (found < 0) {
            fn = CompNewFn(c, fn_reg_name);
        } else {
            fn = c->fns[found];
        }
        if (mangled) free(mangled);
        if (fn) {
            CompSetFnAst(fn, n);
            fn->paramcount = n->fn.pc;
            fn->isasync = n->fn.isasync;
            fn->is_simd = n->fn.is_simd;
            fn->is_adaptive = n->fn.is_adaptive;
            fn->sec_flags = n->fn.sec_flags;
            if (n->fn.ret) strncpy(fn->rettype, n->fn.ret, 63);
            else strcpy(fn->rettype, "any");
            for (int i = 0; i < n->fn.pc; i++) {
                if (n->fn.ptypes[i]) strncpy(fn->paramtypes[i], n->fn.ptypes[i], 63);
                else strcpy(fn->paramtypes[i], "any");
            }
            char *dot = strchr(n->fn.name, '.');
            if (dot) {
                int structnamelen = (int)(dot - n->fn.name);
                char structname[128];
                if (structnamelen < 127) {
                    strncpy(structname, n->fn.name, structnamelen);
                    structname[structnamelen] = '\0';
                    int structidx = -1;
                    for (int i = 0; i < c->structcount; i++) {
                        if (strcmp(c->structs[i].name, structname) == 0) {
                            structidx = i;
                            break;
                        }
                    }
                    if (structidx >= 0) {
                        CompilerStruct *s = &c->structs[structidx];
                        char *methodname = dot + 1;
                        int exists = 0;
                        for (int j = 0; j < s->fc; j++) {
                            if (strcmp(s->fnames[j], methodname) == 0) {
                                exists = 1;
                                break;
                            }
                        }
                        if (!exists) {
                            s->fnames = realloc(s->fnames, (s->fc + 1) * sizeof(char*));
                            s->ftypes = realloc(s->ftypes, (s->fc + 1) * sizeof(char*));
                            s->fnames[s->fc] = strdup(methodname);
                            char sig[512] = "fn(";
                            for (int p = 0; p < n->fn.pc; p++) {
                                if (n->fn.ptypes && n->fn.ptypes[p]) {
                                    strcat(sig, n->fn.ptypes[p]);
                                } else {
                                    strcat(sig, "any");
                                }
                                if (p + 1 < n->fn.pc) strcat(sig, ",");
                            }
                            strcat(sig, ")->");
                            if (n->fn.ret) {
                                strcat(sig, n->fn.ret);
                            } else {
                                strcat(sig, "any");
                            }
                            s->ftypes[s->fc] = strdup(sig);
                            s->fc++;
                        }
                    }
                }
            }
        }
    } else if (n->type == NIMPORT) {
        int islazy = n->decl.isconstflag;  /* set by 'lazy import' parser */
        char finalpath_buf[512];
        char *src = CompResolveImportSource(c, n, finalpath_buf, sizeof(finalpath_buf));
        const char *finalpath = finalpath_buf;
        if (src) {
            int parseerr = 0;
            Node *importedast = Parse(src, &parseerr);
            free(src);
            if (!parseerr && importedast) {
                char savedpath[512];
                CompSafeCopy(savedpath, sizeof(savedpath), c->currentfilepath);
                CompSafeCopy(c->currentfilepath, sizeof(c->currentfilepath), finalpath);
                CompPreregisterFns(c, importedast);
                CompSafeCopy(c->currentfilepath, sizeof(c->currentfilepath), savedpath);
                if (islazy) {
                    /* Lazy: store AST for on-demand compilation later */
                    if (c->lazy_mod_count < 64) {
                        int li = c->lazy_mod_count++;
                        CompSafeCopy(c->lazy_mods[li].path, sizeof(c->lazy_mods[li].path), finalpath);
                        CompSafeCopy(c->lazy_mods[li].savedpath, sizeof(c->lazy_mods[li].savedpath), savedpath);
                        c->lazy_mods[li].ast = importedast;
                        c->lazy_mods[li].loaded = 0;
                        /* Mark all stubs from this file as lazy */
                        for (int fi = 0; fi < c->fncount; fi++) {
                            if (strcmp(c->fns[fi]->file_name, finalpath) == 0) {
                                c->fns[fi]->is_lazy_stub = 1;
                            }
                        }
                    } else {
                        /* Too many lazy mods: fall back to eager */
                        if (c->imported_ast_count < 1024)
                            c->imported_asts[c->imported_ast_count++] = importedast;
                        else NodeFree(importedast);
                    }
                } else {
                    /* Eager: keep AST alive */
                    if (c->imported_ast_count < 1024) {
                        c->imported_asts[c->imported_ast_count++] = importedast;
                    } else {
                        NodeFree(importedast);
                    }
                }
            }
        }
    }
}

void CompPreregisterTypes(Compiler *c, Node *n) {
    if (!n) return;
    switch (n->type) {
        case NPROGRAM:
        case NBLOCK: {
            for (int i = 0; i < n->block.count; i++) {
                CompPreregisterTypes(c, n->block.stmts[i]);
            }
            break;
        }
        case NTYPEALIAS: {
            char *mangled = CompMangleName(c, n->typealias.name);
            const char *alias_reg_name = mangled ? mangled : n->typealias.name;
            int found = 0;
            for (int i = 0; i < c->aliascount; i++) {
                if (strcmp(c->aliases[i].name, alias_reg_name) == 0) {
                    found = 1;
                    break;
                }
            }
            if (!found && c->aliascount < 512) {
                COMP_ENSURE_CAP(c->aliases, c->aliascount, c->aliascap, CompilerTypeAlias); CompilerTypeAlias *a = &c->aliases[c->aliascount++];
                strncpy(a->name, alias_reg_name, 127);
                strncpy(a->target, n->typealias.target, 255);
                a->isopaque = n->typealias.isopaque;
                a->tpc = n->typealias.tpc;
                if (n->typealias.tpc > 0) {
                    a->tparams = malloc(n->typealias.tpc * sizeof(char *));
                    for (int i = 0; i < n->typealias.tpc; i++) {
                        a->tparams[i] = strdup(n->typealias.tparams[i]);
                    }
                } else {
                    a->tparams = NULL;
                }
            }
            if (mangled) {
                int unfound = 0;
                for (int i = 0; i < c->aliascount; i++) {
                    if (strcmp(c->aliases[i].name, n->typealias.name) == 0) {
                        unfound = 1;
                        break;
                    }
                }
                if (!unfound && c->aliascount < 512) {
                    COMP_ENSURE_CAP(c->aliases, c->aliascount, c->aliascap, CompilerTypeAlias); CompilerTypeAlias *a = &c->aliases[c->aliascount++];
                    strncpy(a->name, n->typealias.name, 127);
                    strncpy(a->target, n->typealias.target, 255);
                    a->isopaque = n->typealias.isopaque;
                    a->tpc = n->typealias.tpc;
                    if (n->typealias.tpc > 0) {
                        a->tparams = malloc(n->typealias.tpc * sizeof(char *));
                        for (int i = 0; i < n->typealias.tpc; i++) {
                            a->tparams[i] = strdup(n->typealias.tparams[i]);
                        }
                    } else {
                        a->tparams = NULL;
                    }
                }
                free(mangled);
            }
            break;
        }
        case NSTRUCTDECL: {
            char *mangled = CompMangleName(c, n->strct.name);
            const char *struct_reg_name = mangled ? mangled : n->strct.name;
            if (n->strct.tpc > 0) {
                int found = 0;
                for (int i = 0; i < c->templatecount; i++) {
                    if (strcmp(c->templates[i].name, struct_reg_name) == 0) {
                        found = 1;
                        break;
                    }
                }
                if (!found && c->templatecount < 512) {
                    COMP_ENSURE_CAP(c->templates, c->templatecount, c->templatecap, TemplateDecl); TemplateDecl *t = &c->templates[c->templatecount++];
                    strncpy(t->name, struct_reg_name, 127);
                    t->ast = NodeCopy(n);
                    t->constraintcount = n->strct.constraintcount;
                    if (t->constraintcount > 0 && n->strct.constraintparams && n->strct.constrainttypes) {
                        t->constraintparams = malloc(t->constraintcount * sizeof(char *));
                        t->constrainttypes = malloc(t->constraintcount * sizeof(char *));
                        for (int j = 0; j < t->constraintcount; j++) {
                            t->constraintparams[j] = strdup(n->strct.constraintparams[j]);
                            t->constrainttypes[j] = strdup(n->strct.constrainttypes[j]);
                        }
                    } else {
                        t->constraintparams = NULL;
                        t->constrainttypes = NULL;
                    }
                }
                if (mangled) {
                    int unfound = 0;
                    for (int i = 0; i < c->templatecount; i++) {
                        if (strcmp(c->templates[i].name, n->strct.name) == 0) {
                            unfound = 1;
                            break;
                        }
                    }
                    if (!unfound && c->templatecount < 512) {
                        COMP_ENSURE_CAP(c->templates, c->templatecount, c->templatecap, TemplateDecl); TemplateDecl *t = &c->templates[c->templatecount++];
                        strncpy(t->name, n->strct.name, 127);
                        t->ast = NodeCopy(n);
                        t->constraintcount = n->strct.constraintcount;
                        if (t->constraintcount > 0 && n->strct.constraintparams && n->strct.constrainttypes) {
                            t->constraintparams = malloc(t->constraintcount * sizeof(char *));
                            t->constrainttypes = malloc(t->constraintcount * sizeof(char *));
                            for (int j = 0; j < t->constraintcount; j++) {
                                t->constraintparams[j] = strdup(n->strct.constraintparams[j]);
                                t->constrainttypes[j] = strdup(n->strct.constrainttypes[j]);
                            }
                        } else {
                            t->constraintparams = NULL;
                            t->constrainttypes = NULL;
                        }
                    }
                }
            } else {
                int found = 0;
                for (int i = 0; i < c->structcount; i++) {
                    if (strcmp(c->structs[i].name, struct_reg_name) == 0) {
                        found = 1;
                        break;
                    }
                }
                if (!found) {
                    if (c->structcount >= 512) {
                        CompError(c, n->line, "Too many structs registered (limit 512)");
                        if (mangled) free(mangled);
                        break;
                    }
                    COMP_ENSURE_CAP(c->structs, c->structcount, c->structcap, CompilerStruct); CompilerStruct *s = &c->structs[c->structcount++];
                    strncpy(s->name, struct_reg_name, 127);
                    s->fc = n->strct.fc;
                    s->is_reflect = n->strct.is_reflect;
                    s->fnames = malloc(s->fc * sizeof(char*));
                    s->ftypes = malloc(s->fc * sizeof(char*));
                    for (int i = 0; i < s->fc; i++) {
                        s->fnames[i] = strdup(n->strct.fnames[i]);
                        s->ftypes[i] = strdup(n->strct.ftypes[i]);
                    }
                    s->ic = n->strct.ic;
                    if (s->ic > 0) {
                        s->interfaces = malloc(s->ic * sizeof(char*));
                        for (int i = 0; i < s->ic; i++) {
                            s->interfaces[i] = strdup(n->strct.interfaces[i]);
                        }
                    } else {
                        s->interfaces = NULL;
                    }
                }
                if (mangled) {
                    int unfound = 0;
                    for (int i = 0; i < c->structcount; i++) {
                        if (strcmp(c->structs[i].name, n->strct.name) == 0) {
                            unfound = 1;
                            break;
                        }
                    }
                    if (!unfound && c->structcount < 512) {
                        COMP_ENSURE_CAP(c->structs, c->structcount, c->structcap, CompilerStruct); CompilerStruct *s = &c->structs[c->structcount++];
                        strncpy(s->name, n->strct.name, 127);
                        s->fc = n->strct.fc;
                    s->is_reflect = n->strct.is_reflect;
                        s->fnames = malloc(s->fc * sizeof(char*));
                        s->ftypes = malloc(s->fc * sizeof(char*));
                        for (int i = 0; i < s->fc; i++) {
                            s->fnames[i] = strdup(n->strct.fnames[i]);
                            s->ftypes[i] = strdup(n->strct.ftypes[i]);
                        }
                        s->ic = n->strct.ic;
                        if (s->ic > 0) {
                            s->interfaces = malloc(s->ic * sizeof(char*));
                            for (int i = 0; i < s->ic; i++) {
                                s->interfaces[i] = strdup(n->strct.interfaces[i]);
                            }
                        } else {
                            s->interfaces = NULL;
                        }
                    }
                }
            }
            if (mangled) free(mangled);
            break;
        }
        case NENUMDECL: {
            int found = 0;
            for (int i = 0; i < c->enumcount; i++) {
                if (strcmp(c->enums[i].name, n->enumdecl.name) == 0) {
                    found = 1;
                    break;
                }
            }
            if (!found) {
                if (c->enumcount >= 512) {
                    CompError(c, n->line, "Too many enums registered (limit 512)");
                    break;
                }
                COMP_ENSURE_CAP(c->enums, c->enumcount, c->enumcap, CompilerEnum); CompilerEnum *en = &c->enums[c->enumcount++];
                strncpy(en->name, n->enumdecl.name, 127);
                en->count = n->enumdecl.count;
                en->isadt = n->enumdecl.isadt;
                en->members = malloc(en->count * sizeof(char*));
                en->values = malloc(en->count * sizeof(int64_t));
                for (int i = 0; i < en->count; i++) {
                    en->members[i] = strdup(n->enumdecl.members[i]);
                    en->values[i] = n->enumdecl.values[i];
                }
            }
            break;
        }
        case NINTERFACEDECL: {
            int found = 0;
            for (int i = 0; i < c->interfacecount; i++) {
                if (strcmp(c->interfaces[i].name, n->interfacedecl.name) == 0) {
                    found = 1;
                    break;
                }
            }
            if (!found) {
                if (c->interfacecount >= 512) {
                    CompError(c, n->line, "Too many interfaces registered (limit 512)");
                    break;
                }
                COMP_ENSURE_CAP(c->interfaces, c->interfacecount, c->interfacecap, CompilerInterface); CompilerInterface *inf = &c->interfaces[c->interfacecount++];
                strncpy(inf->name, n->interfacedecl.name, 127);
                inf->count = n->interfacedecl.count;
                inf->fnames = malloc(inf->count * sizeof(char*));
                inf->rettypes = malloc(inf->count * sizeof(char*));
                inf->paramtypes = malloc(inf->count * sizeof(char**));
                inf->paramnames = malloc(inf->count * sizeof(char**));
                inf->paramcounts = malloc(inf->count * sizeof(int));
                inf->hasdefault = malloc(inf->count * sizeof(int));
                inf->defaultbodies = malloc(inf->count * sizeof(Node*));
                for (int i = 0; i < inf->count; i++) {
                    inf->fnames[i] = strdup(n->interfacedecl.fnames[i]);
                    inf->rettypes[i] = strdup(n->interfacedecl.rettypes[i]);
                    inf->paramcounts[i] = n->interfacedecl.paramcounts[i];
                    inf->hasdefault[i] = n->interfacedecl.hasdefault ? n->interfacedecl.hasdefault[i] : 0;
                    inf->defaultbodies[i] = (n->interfacedecl.hasdefault && n->interfacedecl.hasdefault[i]) ? NodeCopy(n->interfacedecl.defaultbodies[i]) : NULL;
                    int pc = inf->paramcounts[i];
                    if (pc > 0) {
                        inf->paramtypes[i] = malloc(pc * sizeof(char*));
                        inf->paramnames[i] = malloc(pc * sizeof(char*));
                        for (int j = 0; j < pc; j++) {
                            inf->paramtypes[i][j] = strdup(n->interfacedecl.paramtypes[i][j]);
                            inf->paramnames[i][j] = strdup(n->interfacedecl.paramnames[i][j]);
                        }
                    } else {
                        inf->paramtypes[i] = NULL;
                        inf->paramnames[i] = NULL;
                    }
                }
                inf->assoccount = n->interfacedecl.assoccount;
                if (inf->assoccount > 0) {
                    inf->assoctypes = malloc(inf->assoccount * sizeof(char*));
                    for (int i = 0; i < inf->assoccount; i++) {
                        inf->assoctypes[i] = strdup(n->interfacedecl.assoctypes[i]);
                    }
                } else {
                    inf->assoctypes = NULL;
                }
            }
            break;
        }
        case NIMPORT: {
            if (n->decl.isconstflag) break;  /* Skip lazy imports  -  pre-registered when loaded */
            char finalpath_buf[512];
            char *src = CompResolveImportSource(c, n, finalpath_buf, sizeof(finalpath_buf));
            const char *finalpath = finalpath_buf;
            if (src) {
                int parseerr = 0;
                Node *importedast = Parse(src, &parseerr);
                free(src);
                if (!parseerr && importedast) {
                    char savedpath[512];
                    CompSafeCopy(savedpath, sizeof(savedpath), c->currentfilepath);
                    CompSafeCopy(c->currentfilepath, sizeof(c->currentfilepath), finalpath);
                    CompPreregisterTypes(c, importedast);
                    CompSafeCopy(c->currentfilepath, sizeof(c->currentfilepath), savedpath);
                    if (c->imported_ast_count < 1024) {
                        c->imported_asts[c->imported_ast_count++] = importedast;
                    } else {
                        NodeFree(importedast);
                    }
                }
            }
            break;
        }
        case NMODULE: {
            char saved_ns[512];
            CompSafeCopy(saved_ns, sizeof(saved_ns), c->current_namespace);
            CompAppendNs(c->current_namespace, sizeof(c->current_namespace), n->single.var);
            if (n->single.expr) CompPreregisterTypes(c, n->single.expr);
            CompSafeCopy(c->current_namespace, sizeof(c->current_namespace), saved_ns);
            break;
        }
        case NUSE:
            /* Pre-pass: use aliases don't need special pre-registration */
            break;
        default: break;
    }
}
static void RunStaticChecksHelper(Compiler *c, Node *n) {
    if (!n) return;
    if (n->type == NPROGRAM || n->type == NBLOCK) {
        for (int i = 0; i < n->block.count; i++) {
            RunStaticChecksHelper(c, n->block.stmts[i]);
        }
    } else if (n->type == NFNDECL) {
        ChkStaticRecUrsion(c, n->fn.body, n->fn.name, 0);
        ChkEffects(c, n->fn.body, n->fn.effect);
        RunStaticChecksHelper(c, n->fn.body);
    } else if (n->type == NIF) {
        RunStaticChecksHelper(c, n->ifn.then);
        if (n->ifn.els) RunStaticChecksHelper(c, n->ifn.els);
    } else if (n->type == NWHILE) {
        RunStaticChecksHelper(c, n->whilen.body);
    } else if (n->type == NFOR) {
        if (n->forn.init) RunStaticChecksHelper(c, n->forn.init);
        if (n->forn.body) RunStaticChecksHelper(c, n->forn.body);
    } else if (n->type == NTRYCATCH) {
        RunStaticChecksHelper(c, n->trycatch.tryblock);
        RunStaticChecksHelper(c, n->trycatch.catchblock);
        if (n->trycatch.finallyblock) RunStaticChecksHelper(c, n->trycatch.finallyblock);
    }
}

static void RunStaticChecks(Compiler *c, Node *program) {
    RunStaticChecksHelper(c, program);
}

static void MarkStaticSafeNodes(Node *n) {
    if (!n) return;
    n->is_static_safe = 1;
    switch (n->type) {
        case NBINOP:
            MarkStaticSafeNodes(n->unop.operand);
            MarkStaticSafeNodes(n->binop.right);
            break;
        case NUNOP:
            MarkStaticSafeNodes(n->unop.operand);
            break;
        case NVARDECL:
        case NCONSTDECL:
            if (n->decl.init) MarkStaticSafeNodes(n->decl.init);
            break;
        case NFNDECL:
            MarkStaticSafeNodes(n->fn.body);
            break;
        case NBLOCK:
        case NPROGRAM:
            for (int i = 0; i < n->block.count; i++) {
                MarkStaticSafeNodes(n->block.stmts[i]);
            }
            break;
        case NIF:
            MarkStaticSafeNodes(n->ifn.cond);
            MarkStaticSafeNodes(n->ifn.then);
            if (n->ifn.els) MarkStaticSafeNodes(n->ifn.els);
            break;
        case NWHILE:
            MarkStaticSafeNodes(n->whilen.cond);
            MarkStaticSafeNodes(n->whilen.body);
            break;
        case NFOR:
            if (n->forn.init) MarkStaticSafeNodes(n->forn.init);
            if (n->forn.cond) MarkStaticSafeNodes(n->forn.cond);
            if (n->forn.post) MarkStaticSafeNodes(n->forn.post);
            MarkStaticSafeNodes(n->forn.body);
            break;
        case NEXPRSTMT:
        case NRETURN:
        case NPRINT:
            if (n->single.expr) MarkStaticSafeNodes(n->single.expr);
            break;
        case NASSIGN:
            MarkStaticSafeNodes(n->assign.target);
            MarkStaticSafeNodes(n->assign.value);
            break;
        case NCALL:
            MarkStaticSafeNodes(n->call.callee);
            for (int i = 0; i < n->call.argc; i++) MarkStaticSafeNodes(n->call.args[i]);
            break;
        default:
            break;
    }
}

int CompCompile(Compiler *c, Node *program) {
    c->type_checking_enabled = gTypeCheckingEnabled;
    c->borrow_checker_enabled = gBorrowCheckerEnabled;
    c->immutable_by_default = gImmutableByDefault;
    c->strict_types = gStrictTypes;
    c->incremental_typing = gIncrementalTyping;
    c->contract_check = gContractCheck;
    c->is_static_mode = gStaticMode;
    c->debug_build = gDebugBuild;
    if (gParallelCompilation <= 0) {
        const char *env_par = getenv("AKSPARALLEL");
        if (!env_par) env_par = getenv("AKS_JOBS");
        if (env_par) {
            gParallelCompilation = atoi(env_par);
            if (gParallelCompilation <= 0) gParallelCompilation = 1;
        }
    }
    if (program && program->type == NPROGRAM) {
        char mod_paths_buf[64][512];
        const char *mod_paths[64];
        int mod_count = 0;
        for (int i = 0; i < program->block.count; i++) {
            Node *stmt = program->block.stmts[i];
            if (stmt && stmt->type == NIMPORT && stmt->single.var && !stmt->decl.isconstflag) {
                const char *path = stmt->single.var;
                char *resolved = PkgResolveImport(path, c->currentfilepath);
                const char *use_path = resolved ? resolved : path;
                int already = 0;
                for (int m = 0; m < c->module_count; m++) {
                    if (strcmp(c->modules[m].name, path) == 0 ||
                        strcmp(c->modules[m].path, use_path) == 0) {
                        already = 1; break;
                    }
                }
                for (int m = 0; m < c->compiled_file_count; m++) {
                    if (strcmp(c->compiled_files[m], use_path) == 0) {
                        already = 1; break;
                    }
                }
                if (!already && mod_count < 64) {
                    strncpy(mod_paths_buf[mod_count], use_path, 511);
                    mod_paths_buf[mod_count][511] = '\0';
                    mod_paths[mod_count] = mod_paths_buf[mod_count];
                    mod_count++;
                }
                if (resolved) free(resolved);
            }
        }
        if (mod_count > 1 || (gParallelCompilation && mod_count > 0)) {
            CompilerParallelCompileModules(c, mod_paths, mod_count);
            int topo_order[256];
            int topo_count = 0;
            if (!CompilerSortModulesTopological(c, topo_order, &topo_count)) {
                CompError(c, 1, "CircularImportError: circular dependency detected among imported modules");
            }
        }
    }
    CompASTSpecialize(c, program, program);
    CompPreregisterTypes(c, program);
    CompPreregisterFns(c, program);
    if (c->type_checking_enabled) {
        NodeFlowTypeCheck(c, program);
        RunStaticChecks(c, program);
        ShapesCheckProgram(c, program);
        EffectsCheckProgram(c, program);
        VerifierCheckProgram(c, program);
        if (gIncrementalTyping || gStrictTypes || c->is_static_mode) {
            if (!TyperRun(c, program)) {
                c->haderror = 1;
            }
        }
    }
    if (gBorrowCheckerEnabled || c->is_static_mode) {
        CompResetBorrowState(c);
        if (gBorrowCheckerEnabled) CompCheckBorrows(c, program, program);
        if (!c->haderror) {
            MarkStaticSafeNodes(program);
        }
    }
    program = NodeCseOpt(program);
    program = NodeOpt(program);
    program = NodeInlineOpt(program);
    program = NodeCseOpt(program);
    program = NodeOpt(program);
    program = NodeDceOpt(program);
    NodeEscapeAnalysis(program);
    if (program && program->type == NPROGRAM) {
        if (c->mir_mod) {
            MIRFreeModule((MIRModule *)c->mir_mod);
            c->mir_mod = NULL;
        }
        MIRModule *mir = MIRLowerProgram(program, NULL);
        if (mir) {
            MIRRunStandardPasses(mir);
            MIRVerify(mir, stderr);
            c->mir_mod = mir;
            for (int fi = 0; fi < c->fncount; fi++) {
                if (c->fns[fi] && c->fns[fi]->name[0]) {
                    c->fns[fi]->autopar_plan = AksAutoParTryBuildPlan(mir, c->fns[fi]->name);
                }
            }
        }
    }
    CompEmitNode(c,program);
    while (c->fns[0]->defer_count > 0) {
        c->fns[0]->defer_count--;
        CompEmitNode(c, c->fns[0]->defers[c->fns[0]->defer_count]);
    }
    CompilerParallelOptimizeBytecode(c);
    ChunkWrite(&c->fns[0]->chunk, OPHALT, 0);
    return !c->haderror;
}

int CompWrt(Compiler *c, const char *path) {
    FILE *f=fopen(path,"wb");
    if(!f){ perror(path); return 0; }

    // header
    uint32_t magic=AKSMAGIC;
    uint16_t version=AKSVERSION;
    uint16_t flags=0;
    uint32_t fncount=(uint32_t)c->fncount;
    uint32_t strcount=(uint32_t)c->strcount;

    fwrite(&magic,4,1,f);
    fwrite(&version,2,1,f);
    fwrite(&flags,2,1,f);
    fwrite(&fncount,4,1,f);
    fwrite(&strcount,4,1,f);

    // string pool
    for(int i=0;i<c->strcount;i++){
        uint32_t len=(uint32_t)strlen(c->strpool[i]);
        fwrite(&len,4,1,f);
        fwrite(c->strpool[i],1,len,f);
    }

    // functions
    for(int i=0;i<c->fncount;i++){
        FnProto *fn=c->fns[i];
        uint32_t nlen=(uint32_t)strlen(fn->name);
        fwrite(&nlen,4,1,f);
        fwrite(fn->name,1,nlen,f);
        uint32_t pc=(uint32_t)fn->paramcount;
        fwrite(&pc,4,1,f);
        uint32_t Lc=(uint32_t)fn->localcount;
        fwrite(&Lc,4,1,f);
        uint32_t codesize=(uint32_t)fn->chunk.count;
        fwrite(&codesize,4,1,f);
        fwrite(fn->chunk.code,1,fn->chunk.count,f);

        uint8_t isasync = (uint8_t)fn->isasync;
        fwrite(&isasync, 1, 1, f);

        for (int p = 0; p < fn->paramcount; p++) {
            const char *locname = (p < fn->localcount && fn->locals && fn->locals[p].name[0]) ? fn->locals[p].name : "";
            uint32_t plen = (uint32_t)strlen(locname);
            fwrite(&plen, 4, 1, f);
            if (plen > 0) fwrite(locname, 1, plen, f);
        }

        // Write file_name
        const char *fname = fn->file_name[0] ? fn->file_name : "";
        uint32_t flen = (uint32_t)strlen(fname);
        fwrite(&flen, 4, 1, f);
        if (flen > 0) {
            fwrite(fname, 1, flen, f);
        }

        // Write lines array
        if (fn->chunk.lines && codesize > 0) {
            fwrite(fn->chunk.lines, sizeof(int), codesize, f);
        } else {
            int *zeros = calloc(codesize > 0 ? codesize : 1, sizeof(int));
            fwrite(zeros, sizeof(int), codesize, f);
            free(zeros);
        }
    }

    // Write struct count
    uint32_t structcount = (uint32_t)c->structcount;
    fwrite(&structcount, 4, 1, f);
    
    // Write structs
    for (int i = 0; i < c->structcount; i++) {
        CompilerStruct *s = &c->structs[i];
        
        // Write struct name
        const char *sname = s->name[0] ? s->name : "";
        uint32_t nlen = (uint32_t)strlen(sname);
        fwrite(&nlen, 4, 1, f);
        if (nlen > 0) fwrite(sname, 1, nlen, f);
        
        // Write field count
        uint32_t fc = (uint32_t)s->fc;
        fwrite(&fc, 4, 1, f);
        
        // Write fields
        for (int j = 0; j < s->fc; j++) {
            // Field name
            const char *fldname = (s->fnames && s->fnames[j]) ? s->fnames[j] : "";
            uint32_t fnlen = (uint32_t)strlen(fldname);
            fwrite(&fnlen, 4, 1, f);
            if (fnlen > 0) fwrite(fldname, 1, fnlen, f);
            
            // Field type
            const char *fldtype = (s->ftypes && s->ftypes[j]) ? s->ftypes[j] : "any";
            uint32_t ftlen = (uint32_t)strlen(fldtype);
            fwrite(&ftlen, 4, 1, f);
            if (ftlen > 0) fwrite(fldtype, 1, ftlen, f);
        }
        
        // Write interface count
        uint32_t ic = (uint32_t)s->ic;
        fwrite(&ic, 4, 1, f);
        
        // Write interfaces
        for (int j = 0; j < s->ic; j++) {
            const char *intfname = (s->interfaces && s->interfaces[j]) ? s->interfaces[j] : "";
            uint32_t inlen = (uint32_t)strlen(intfname);
            fwrite(&inlen, 4, 1, f);
            if (inlen > 0) fwrite(intfname, 1, inlen, f);
        }
    }

    fclose(f);
    return 1;
}

