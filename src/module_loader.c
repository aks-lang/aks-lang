// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "compiler_internal.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

char *CompReadFile(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    rewind(file);
    char *buffer = malloc(size + 1);
    if (!buffer) { fclose(file); return NULL; }
    size_t readbytes = fread(buffer, 1, size, file);
    buffer[readbytes] = '\0';
    fclose(file);
    return buffer;
}

int CompIsCHeaderPath(const char *path) {
    if (!path) return 0;
    size_t plen = strlen(path);
    return (plen >= 2 && strcmp(path + plen - 2, ".h") == 0);
}

char *CompLoadImportSource(const Node *import_node, const char *finalpath) {
    if (!finalpath) return NULL;
    if ((import_node && import_node->single.is_c) || CompIsCHeaderPath(finalpath)) {
        return AKSBindHeadersToStr(finalpath, 0, NULL);
    }
    return CompReadFile(finalpath);
}

char *CompResolveImportSource(Compiler *c, const Node *import_node, char *out_finalpath, size_t out_sz) {
    const char *path = import_node->single.var;
    char *resolved = PkgResolveImport(path, c->currentfilepath);
    snprintf(out_finalpath, out_sz, "%s", resolved ? resolved : path);
    if (resolved) free(resolved);
    return CompLoadImportSource(import_node, out_finalpath);
}


void CompRegisterSymbol(Compiler *c, const char *name, int visibility,
                            const char *source_file, const char *ns) {
    if (c->mod_symbol_count >= 4096) return;
    CompilerSymbol *sym = &c->mod_symbols[c->mod_symbol_count++];
    CompSafeCopy(sym->name, sizeof(sym->name), name);
    sym->visibility = visibility;
    CompSafeCopy(sym->source_file, sizeof(sym->source_file), source_file);
    CompSafeCopy(sym->namespace_, sizeof(sym->namespace_), ns);
}

/* Check if a symbol is visible from current context; emit error if not */
void CompCheckSymbolVisibility(Compiler *c, const char *name, int line) {
    if (!name) return;
    for (int i = 0; i < c->mod_symbol_count; i++) {
        CompilerSymbol *sym = &c->mod_symbols[i];
        if (strcmp(sym->name, name) != 0) continue;
        if (sym->visibility == VIS_PUB || sym->visibility == VIS_DEFAULT) return;
        if (sym->visibility == VIS_PRIVATE) {
            /* Private: caller must be in the same namespace */
            if (strcmp(c->current_namespace, sym->namespace_) != 0) {
                char errbuf[512];
                snprintf(errbuf, sizeof(errbuf),
                         "VisibilityError: '%s' is private to module '%s'",
                         name, sym->namespace_[0] ? sym->namespace_ : "(top-level)");
                CompError(c, line, errbuf);
            }
            return;
        }
        if (sym->visibility == VIS_INTERNAL) {
            /* Internal: caller must be in the same file */
            if (strcmp(c->currentfilepath, sym->source_file) != 0) {
                char errbuf[768];
                snprintf(errbuf, sizeof(errbuf),
                         "VisibilityError: '%.128s' is internal to file '%.511s'",
                         name, sym->source_file);
                CompError(c, line, errbuf);
            }
            return;
        }
    }
}

/* Build a mangled name: "namespace::name" or "name" if no namespace */
char *CompMangleName(Compiler *c, const char *name) {
    if (c->current_namespace[0] == '\0') return NULL; /* no mangling */
    int len = (int)(strlen(c->current_namespace) + 2 + strlen(name) + 1);
    char *mangled = malloc(len);
    snprintf(mangled, len, "%s::%s", c->current_namespace, name);
    return mangled;
}

/* Register a use-alias */
void CompRegisterUseAlias(Compiler *c, const char *alias, const char *target,
                              int visibility, const char *source_file) {
    for (int i = 0; i < c->use_alias_count; i++) {
        if (strcmp(c->use_aliases[i].name, alias) == 0 && strcmp(c->use_aliases[i].target, target) == 0) {
            return;
        }
    }
    if (c->use_alias_count >= 512) return;
    UseAlias *ua = &c->use_aliases[c->use_alias_count++];
    strncpy(ua->name, alias, 255); ua->name[255] = '\0';
    strncpy(ua->target, target, 255); ua->target[255] = '\0';
    ua->visibility = visibility;
    strncpy(ua->source_file, source_file ? source_file : "", 511);
    ua->source_file[511] = '\0';
}

void CompRegisterAliasHelper(Compiler *c, const char *alias, const char *target,
                                 int visibility, const char *source_file) {
    CompRegisterUseAlias(c, alias, target, visibility, source_file);
    if (c->current_namespace[0] != '\0') {
        char *mangled = CompMangleName(c, alias);
        if (mangled) {
            CompRegisterUseAlias(c, mangled, target, visibility, source_file);
            free(mangled);
        }
    }
}

/* Forward declaration needed by preregister_all_uses */
void CompRegisterUseNode(Compiler *c, Node *n);

/* Recursively pre-register all NUSE aliases in the AST tree, including
 * those inside NMODULE blocks (pub use re-exports). Push/pop namespace
 * so that e.g. module wrapper { pub use foo::bar; } registers
 * both 'bar->foo::bar' and 'wrapper::bar->foo::bar'. */
void CompPreregisterAllUses(Compiler *c, Node *n) {
    if (!n) return;
    if (n->type == NUSE) {
        CompRegisterUseNode(c, n);
        return;
    }
    if (n->type == NMODULE) {
        char saved_ns[512];
        CompSafeCopy(saved_ns, sizeof(saved_ns), c->current_namespace);
        CompAppendNs(c->current_namespace, sizeof(c->current_namespace), n->single.var);
        CompPreregisterAllUses(c, n->single.expr);
        CompSafeCopy(c->current_namespace, sizeof(c->current_namespace), saved_ns);
        return;
    }
    if (n->type == NPROGRAM || n->type == NBLOCK) {
        for (int i = 0; i < n->block.count; i++) {
            CompPreregisterAllUses(c, n->block.stmts[i]);
        }
    }
}

void CompRegisterUseNode(Compiler *c, Node *n) {
    if (!n || n->type != NUSE) return;
    const char *target = n->decl.tname;
    if (!target) return;
    int vis = n->decl.visibility;
    size_t tlen = strlen(target);
    if (tlen >= 3 && strcmp(target + tlen - 3, "::*") == 0) {
        char ns_prefix[256];
        size_t pcopy = (tlen - 3 < sizeof(ns_prefix) - 1) ? (tlen - 3) : (sizeof(ns_prefix) - 1);
        memcpy(ns_prefix, target, pcopy);
        ns_prefix[pcopy] = '\0';
        size_t pfx_len = strlen(ns_prefix);
        for (int fi = 0; fi < c->fncount; fi++) {
            const char *fname = c->fns[fi]->name;
            if (strncmp(fname, ns_prefix, pfx_len) == 0 && fname[pfx_len] == ':' && fname[pfx_len+1] == ':') {
                const char *basename = fname + pfx_len + 2;
                int sym_vis = VIS_PUB;
                for (int si = 0; si < c->mod_symbol_count; si++) {
                    if (strcmp(c->mod_symbols[si].name, fname) == 0) {
                        sym_vis = c->mod_symbols[si].visibility;
                        break;
                    }
                }
                if (sym_vis == VIS_PUB || sym_vis == VIS_DEFAULT) {
                    CompRegisterAliasHelper(c, basename, fname, vis, c->currentfilepath);
                }
            }
        }
    } else {
        const char *last_sep = strrchr(target, ':');
        if (last_sep && last_sep > target && *(last_sep-1) == ':') {
            const char *basename = last_sep + 1;
            CompRegisterAliasHelper(c, basename, target, vis, c->currentfilepath);
            CompRegisterAliasHelper(c, target, target, vis, c->currentfilepath);
        }
    }
}

/* Resolve a name through the alias table; returns target name or NULL */
const char *CompResolveAlias(Compiler *c, const char *name) {
    if (!name) return NULL;
    for (int i = 0; i < c->use_alias_count; i++) {
        if (strcmp(c->use_aliases[i].name, name) == 0) {
            return c->use_aliases[i].target;
        }
    }
    return NULL;
}


/* Compile a lazy module on first use. Finds the entry by path, runs
 * preregistertypes + emitnode on the stored AST, then marks it loaded. */
void CompLoadLazyModule(Compiler *c, const char *filepath) {
    for (int i = 0; i < c->lazy_mod_count; i++) {
        if (c->lazy_mods[i].loaded) continue;
        if (strcmp(c->lazy_mods[i].path, filepath) != 0) continue;
        /* Mark loaded first to prevent re-entry */
        c->lazy_mods[i].loaded = 1;
        Node *ast = c->lazy_mods[i].ast;
        if (!ast) return;
        /* Save compiler context before compiling lazy module */
        FnProto *saved_current = c->current;
        char saved_fp[512];
        CompSafeCopy(saved_fp, sizeof(saved_fp), c->currentfilepath);
        char saved_ns[512];
        CompSafeCopy(saved_ns, sizeof(saved_ns), c->current_namespace);

        CompSafeCopy(c->currentfilepath, sizeof(c->currentfilepath), c->lazy_mods[i].path);
        c->current_namespace[0] = '\0';

        /* Run type pre-registration (structs etc.) then emit */
        CompPreregisterTypes(c, ast);
        CompEmitNode(c, ast);

        /* Restore compiler context */
        c->current = saved_current;
        strncpy(c->currentfilepath, saved_fp, 511);
        c->currentfilepath[511] = '\0';
        strncpy(c->current_namespace, saved_ns, 511);
        c->current_namespace[511] = '\0';

        /* Clear stubs for all fns from this module */
        for (int fi = 0; fi < c->fncount; fi++) {
            if (strcmp(c->fns[fi]->file_name, filepath) == 0) {
                c->fns[fi]->is_lazy_stub = 0;
            }
        }
        /* Keep AST alive until compiler cleanup (same as eager imports) */
        if (c->imported_ast_count < 1024) {
            c->imported_asts[c->imported_ast_count++] = ast;
        } else {
            NodeFree(ast);
        }
        c->lazy_mods[i].ast = NULL;
        return;
    }
}


Module *CompilerFindModule(Compiler *c, const char *name) {
    if (!c || !name) return NULL;
    for (int i = 0; i < c->module_count; i++) {
        if (strcmp(c->modules[i].name, name) == 0) return &c->modules[i];
    }
    return NULL;
}

Module *CompilerAddModule(Compiler *c, const char *name, const char *path, Node *ast) {
    if (!c || !name) return NULL;
    Module *m = CompilerFindModule(c, name);
    if (m) return m;
    if (c->module_count >= c->module_cap) {
        int newcap = c->module_cap ? c->module_cap * 2 : 8;
        if (newcap > 256) newcap = 256;
        if (c->module_count >= newcap) return NULL;
        Module *nm = realloc(c->modules, (size_t)newcap * sizeof(Module));
        if (!nm) return NULL;
        c->modules = nm;
        c->module_cap = newcap;
    }
    m = &c->modules[c->module_count++];
    memset(m, 0, sizeof(Module));
    strncpy(m->name, name, 255);
    if (path) strncpy(m->path, path, 511);
    m->ast = ast;
    m->is_loaded = 1;
    return m;
}

static int TopoDFS(Compiler *c, int idx, int *visited, int *order, int *count) {
    if (visited[idx] == 1) return 0; /* cycle detected */
    if (visited[idx] == 2) return 1; /* already processed */
    visited[idx] = 1;
    Module *m = &c->modules[idx];
    for (int d = 0; d < m->dep_count; d++) {
        for (int j = 0; j < c->module_count; j++) {
            if (strcmp(c->modules[j].name, m->dependencies[d]) == 0 ||
                strcmp(c->modules[j].path, m->dependencies[d]) == 0) {
                if (!TopoDFS(c, j, visited, order, count)) return 0;
                break;
            }
        }
    }
    visited[idx] = 2;
    order[(*count)++] = idx;
    return 1;
}

int CompilerSortModulesTopological(Compiler *c, int *out_order, int *out_count) {
    if (!c || !out_order || !out_count) return 0;
    *out_count = 0;
    int visited[256] = {0};
    for (int i = 0; i < c->module_count; i++) {
        if (visited[i] == 0) {
            if (!TopoDFS(c, i, visited, out_order, out_count)) {
                return 0; /* circular dependency */
            }
        }
    }
    return 1;
}

int HasCircularDependency(Module *m, const char *dep_name) {
    if (!m || !dep_name) return 0;
    for (int i = 0; i < m->dep_count; i++) {
        if (strcmp(m->dependencies[i], dep_name) == 0) return 1;
    }
    return 0;
}

int CompilerCheckIncremental(Compiler *c, const char *filepath) {
    if (!c || !filepath) return 0;
    if (!gIncrementalTyping && !c->incremental_typing) return 0;
    static FileInfo cache[256];
    static int cache_count = 0;

    FILE *f = fopen(filepath, "rb");
    if (!f) return 0;
    uint32_t h = 2166136261u;
    uint8_t buf[4096];
    size_t nr;
    uint64_t total_sz = 0;
    while ((nr = fread(buf, 1, sizeof(buf), f)) > 0) {
        total_sz += nr;
        for (size_t i = 0; i < nr; i++) {
            h ^= buf[i];
            h *= 16777619u;
        }
    }
    fclose(f);

    for (int i = 0; i < cache_count; i++) {
        if (strcmp(cache[i].path, filepath) == 0) {
            if (cache[i].hash == h && cache[i].mtime == total_sz) {
                return 1; /* unchanged */
            }
            cache[i].hash = h;
            cache[i].mtime = total_sz;
            return 0; /* modified */
        }
    }
    if (cache_count < 256) {
        strncpy(cache[cache_count].path, filepath, sizeof(cache[cache_count].path) - 1);
        cache[cache_count].path[sizeof(cache[cache_count].path) - 1] = '\0';
        cache[cache_count].hash = h;
        cache[cache_count].mtime = total_sz;
        cache_count++;
    }
    return 0;
}

void CompilerTrackFunctionDependency(Compiler *c, const char *caller, const char *callee) {
    if (!c || !caller || !callee) return;
    for (int i = 0; i < c->module_count; i++) {
        if (strcmp(c->modules[i].name, caller) == 0 && c->modules[i].dep_count < 32) {
            strncpy(c->modules[i].dependencies[c->modules[i].dep_count++], callee, 255);
            break;
        }
    }
}

typedef struct {
    const char *filepath;
    Node       *ast;
    int         parse_error;
} ParallelModuleTask;

static void ParallelParseRun(ParallelModuleTask *task) {
    char *src = CompIsCHeaderPath(task->filepath)
        ? AKSBindHeadersToStr(task->filepath, 0, NULL)
        : CompReadFile(task->filepath);
    if (!src) {
        task->parse_error = 1;
        task->ast = NULL;
        return;
    }
    task->ast = Parse(src, &task->parse_error);
    free(src);
    if (!task->parse_error && task->ast) {
        task->ast = NodeOpt(task->ast);
        task->ast = NodeCseOpt(task->ast);
    }
}

#ifdef _WIN32
static DWORD WINAPI ParallelParseWorker(LPVOID param) {
    ParallelParseRun((ParallelModuleTask *)param);
    return 0;
}
#else
#include <pthread.h>
static void *ParallelParseWorkerPOSIX(void *param) {
    ParallelParseRun((ParallelModuleTask *)param);
    return NULL;
}
#endif

int CompilerParallelCompileModules(Compiler *c, const char **module_paths, int count) {
    if (!c || !module_paths || count <= 0) return 0;
    if (count == 1) {
        char *src = CompIsCHeaderPath(module_paths[0])
            ? AKSBindHeadersToStr(module_paths[0], 0, NULL)
            : CompReadFile(module_paths[0]);
        if (!src) return 0;
        int err = 0;
        Node *ast = Parse(src, &err);
        free(src);
        if (err || !ast) return 0;
        CompilerAddModule(c, module_paths[0], module_paths[0], ast);
        if (c->imported_ast_count < 1024) {
            c->imported_asts[c->imported_ast_count++] = ast;
        }
        return 1;
    }

#ifdef _WIN32
    ParallelModuleTask tasks[64];
    HANDLE threads[64];
    int n = count > 64 ? 64 : count;
    for (int i = 0; i < n; i++) {
        tasks[i].filepath = module_paths[i];
        tasks[i].ast = NULL;
        tasks[i].parse_error = 0;
        threads[i] = CreateThread(NULL, 0, ParallelParseWorker, &tasks[i], 0, NULL);
    }
    WaitForMultipleObjects(n, threads, TRUE, INFINITE);
    for (int i = 0; i < n; i++) {
        CloseHandle(threads[i]);
        if (!tasks[i].parse_error && tasks[i].ast) {
            CompilerAddModule(c, tasks[i].filepath, tasks[i].filepath, tasks[i].ast);
            if (c->imported_ast_count < 1024) {
                c->imported_asts[c->imported_ast_count++] = tasks[i].ast;
            }
        }
    }
    return 1;
#else
    ParallelModuleTask tasks[64];
    pthread_t threads[64];
    int n = count > 64 ? 64 : count;
    for (int i = 0; i < n; i++) {
        tasks[i].filepath = module_paths[i];
        tasks[i].ast = NULL;
        tasks[i].parse_error = 0;
        pthread_create(&threads[i], NULL, ParallelParseWorkerPOSIX, &tasks[i]);
    }
    for (int i = 0; i < n; i++) {
        pthread_join(threads[i], NULL);
        if (!tasks[i].parse_error && tasks[i].ast) {
            CompilerAddModule(c, tasks[i].filepath, tasks[i].filepath, tasks[i].ast);
            if (c->imported_ast_count < 1024) {
                c->imported_asts[c->imported_ast_count++] = tasks[i].ast;
            }
        }
    }
    return 1;
#endif
}

