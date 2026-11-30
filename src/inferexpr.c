// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "compiler_internal.h"
#include "typer.h"

static const char *LegacyTypeNameFromSType(Compiler *c, SType *t) {
    if (!t) return "any";
    switch (t->kind) {
        case STYPE_INT:   return "int";
        case STYPE_FLOAT: return "float";
        case STYPE_STR:   return "string";
        case STYPE_BOOL:  return "bool";
        case STYPE_VOID:  return "void";
        case STYPE_NEVER: return "!";
        case STYPE_UNKNOWN:
            return (t->name[0] ? t->name : "any");
        default: {
            char buf[256];
            const char *nm = StypeName(t, buf, sizeof(buf));
            if (c) {
                int sid = AddStr(c, nm);
                return c->strpool[sid];
            }
            return t->name[0] ? t->name : "any";
        }
    }
}

SType *CompInferExprSType(Compiler *c, Node *expr) {
    if (!expr) return c ? StypeInternGet(c, STYPE_VOID, "void") : NULL;
    if (!c) return expr->stype;
    if (expr->stype && expr->stype->kind != STYPE_UNKNOWN && expr->stype->kind != STYPE_GENERIC) {
        return expr->stype;
    }
    SType *res = NULL;
    switch (expr->type) {
        case NINT:   res = StypeInternGet(c, STYPE_INT, "int"); break;
        case NFLOAT: res = StypeInternGet(c, STYPE_FLOAT, "float"); break;
        case NSTR:   res = StypeInternGet(c, STYPE_STR, "str"); break;
        case NBOOL:  res = StypeInternGet(c, STYPE_BOOL, "bool"); break;
        case NNULL:  res = StypeInternGet(c, STYPE_UNKNOWN, "null"); break;
        case NARRLIT: {
            SType *elem = StypeInternGet(c, STYPE_UNKNOWN, "any");
            if (expr->arrlit.count > 0 && expr->arrlit.elems[0]) {
                elem = CompInferExprSType(c, expr->arrlit.elems[0]);
            }
            res = StypeMakeArray(c, elem, expr->arrlit.count);
            break;
        }
        case NTUPLE: {
            SType *elems[32];
            int cnt = expr->tuple.count < 32 ? expr->tuple.count : 32;
            for (int i = 0; i < cnt; i++) {
                elems[i] = CompInferExprSType(c, expr->tuple.elems[i]);
            }
            res = StypeMakeTuple(c, elems, cnt);
            break;
        }
        case NNEW: {
            if (expr->newobj.tc > 0 && expr->newobj.name) {
                char mangled[256];
                int len = snprintf(mangled, sizeof(mangled), "%s", expr->newobj.name);
                for (int i = 0; i < expr->newobj.tc; i++) {
                    char argmangled[128];
                    CompMangleTypeName(expr->newobj.targs[i], argmangled, sizeof(argmangled));
                    len += snprintf(mangled + len, sizeof(mangled) - len, "_%s", argmangled);
                }
                res = StypeResolve(c, mangled);
            } else {
                res = StypeResolve(c, expr->newobj.name ? expr->newobj.name : "Object");
            }
            break;
        }
        case NSTRUCTINIT:
            if (expr->structinit.typename) res = StypeResolve(c, expr->structinit.typename);
            else if (expr->structinit.spread) res = CompInferExprSType(c, expr->structinit.spread);
            else res = StypeResolve(c, "Object");
            break;
        case NCHAINEDCMP:
            res = StypeInternGet(c, STYPE_BOOL, "bool");
            break;
        case NIDENT: {
            int slot = CompResolveLocal(c, expr->sval);
            if (slot >= 0) {
                res = StypeResolve(c, c->current->locals[slot].typename);
                break;
            }
            const char *sep = expr->sval ? strstr(expr->sval, "::") : NULL;
            if (!sep && expr->sval) sep = strchr(expr->sval, '.');
            if (sep) {
                char pre[128];
                size_t plen = (size_t)(sep - expr->sval);
                if (plen >= sizeof(pre)) plen = sizeof(pre) - 1;
                strncpy(pre, expr->sval, plen);
                pre[plen] = '\0';
                for (int i = 0; i < c->enumcount; i++) {
                    if (strcmp(c->enums[i].name, pre) == 0) {
                        res = StypeInternGet(c, STYPE_ENUM, c->enums[i].name);
                        break;
                    }
                }
            } else if (expr->sval && strcmp(expr->sval, "None") == 0) {
                res = StypeResolve(c, "Option");
            } else if (expr->sval) {
                for (int i = 0; i < c->enumcount && !res; i++) {
                    for (int m = 0; m < c->enums[i].count; m++) {
                        if (strcmp(c->enums[i].members[m], expr->sval) == 0) {
                            res = StypeInternGet(c, STYPE_ENUM, c->enums[i].name);
                            break;
                        }
                    }
                }
            }
            if (!res) res = StypeInternGet(c, STYPE_UNKNOWN, "any");
            break;
        }
        case NCAST:
            res = StypeResolve(c, expr->cast.targettype ? expr->cast.targettype : "any");
            break;
        case NBINOP: {
            const char *op = expr->binop.op ? expr->binop.op : "+";
            if (strcmp(op, "as") == 0 && expr->binop.right && expr->binop.right->sval) {
                res = StypeResolve(c, expr->binop.right->sval);
            } else if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0 || strcmp(op, "<") == 0 ||
                       strcmp(op, ">") == 0 || strcmp(op, "<=") == 0 || strcmp(op, ">=") == 0 ||
                       strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) {
                res = StypeInternGet(c, STYPE_BOOL, "bool");
            } else {
                SType *lt = CompInferExprSType(c, expr->binop.left);
                SType *rt = CompInferExprSType(c, expr->binop.right);
                if (strcmp(op, "+") == 0 && ((lt && lt->kind == STYPE_STR) || (rt && rt->kind == STYPE_STR))) {
                    res = StypeInternGet(c, STYPE_STR, "str");
                } else if ((lt && lt->kind == STYPE_FLOAT) || (rt && rt->kind == STYPE_FLOAT)) {
                    res = StypeInternGet(c, STYPE_FLOAT, "float");
                } else if ((lt && lt->kind == STYPE_INT) && (rt && rt->kind == STYPE_INT)) {
                    res = StypeInternGet(c, STYPE_INT, "int");
                } else {
                    res = StypeInternGet(c, STYPE_UNKNOWN, "any");
                }
            }
            break;
        }
        case NTRYPROPAGATE: {
            const char *tname = LegacyTypeNameFromSType(c, CompInferExprSType(c, expr->single.expr));
            res = StypeResolve(c, CompGetPayLoadType(c, tname));
            break;
        }
        case NUNOP: {
            if (expr->unop.op && strcmp(expr->unop.op, "!") == 0) {
                res = StypeInternGet(c, STYPE_BOOL, "bool");
            } else {
                SType *lt = CompInferExprSType(c, expr->unop.operand);
                if (expr->unop.op && strcmp(expr->unop.op, "*") == 0 && lt && lt->inner) {
                    res = lt->inner;
                } else {
                    res = lt;
                }
            }
            break;
        }
        case NCALL: {
            if (expr->call.callee && expr->call.callee->type == NIDENT && expr->call.callee->sval) {
                const char *csval = expr->call.callee->sval;
                if (strcmp(csval, "@embedFile") == 0 || strcmp(csval, "embed_file") == 0 || strcmp(csval, "EmbedFile") == 0) {
                    res = StypeResolve(c, "array");
                } else if (strcmp(csval, "@embedFileSize") == 0 || strcmp(csval, "embed_file_size") == 0 || strcmp(csval, "EmbedFileSize") == 0) {
                    res = StypeInternGet(c, STYPE_INT, "int");
                } else if (strcmp(csval, "Some") == 0) {
                    res = StypeResolve(c, "Option");
                } else if (strcmp(csval, "Ok") == 0 || strcmp(csval, "Err") == 0) {
                    res = StypeResolve(c, "Result");
                } else {
                    const char *sep = strstr(csval, "::");
                    if (!sep) sep = strchr(csval, '.');
                    if (sep) {
                        char pre[128];
                        size_t plen = (size_t)(sep - csval);
                        if (plen >= sizeof(pre)) plen = sizeof(pre) - 1;
                        strncpy(pre, csval, plen);
                        pre[plen] = '\0';
                        const char *post = (*sep == ':') ? (sep + 2) : (sep + 1);
                        for (int i = 0; i < c->enumcount && !res; i++) {
                            if (strcmp(c->enums[i].name, pre) == 0) {
                                for (int m = 0; m < c->enums[i].count; m++) {
                                    if (strcmp(c->enums[i].members[m], post) == 0) {
                                        res = StypeInternGet(c, STYPE_ENUM, c->enums[i].name);
                                        break;
                                    }
                                }
                            }
                        }
                    }
                    if (!res) {
                        int fnid = CompResolveGlobal(c, csval, 0);
                        if (fnid >= 0) res = StypeResolve(c, c->fns[fnid]->rettype);
                    }
                }
            } else if (expr->call.callee && expr->call.callee->type == NMEMBER &&
                       expr->call.callee->member.obj && expr->call.callee->member.obj->type == NIDENT) {
                for (int i = 0; i < c->enumcount && !res; i++) {
                    if (strcmp(c->enums[i].name, expr->call.callee->member.obj->sval) == 0) {
                        for (int m = 0; m < c->enums[i].count; m++) {
                            if (strcmp(c->enums[i].members[m], expr->call.callee->member.field) == 0) {
                                res = StypeInternGet(c, STYPE_ENUM, c->enums[i].name);
                                break;
                            }
                        }
                    }
                }
                if (!res) {
                    char fullname[256];
                    snprintf(fullname, sizeof(fullname), "%s.%s", expr->call.callee->member.obj->sval, expr->call.callee->member.field);
                    int fnid = CompResolveGlobal(c, fullname, 0);
                    if (fnid >= 0) res = StypeResolve(c, c->fns[fnid]->rettype);
                }
            }
            if (!res) res = StypeInternGet(c, STYPE_UNKNOWN, "any");
            break;
        }
        case NMEMBER: {
            if (expr->member.obj && expr->member.obj->type == NIDENT) {
                for (int i = 0; i < c->enumcount && !res; i++) {
                    if (strcmp(c->enums[i].name, expr->member.obj->sval) == 0) {
                        for (int m = 0; m < c->enums[i].count; m++) {
                            if (strcmp(c->enums[i].members[m], expr->member.field) == 0) {
                                res = StypeInternGet(c, STYPE_ENUM, c->enums[i].name);
                                break;
                            }
                        }
                    }
                }
            }
            if (!res) {
                const char *objtype = LegacyTypeNameFromSType(c, CompInferExprSType(c, expr->member.obj));
                if (objtype) {
                    char cleantype[128];
                    strncpy(cleantype, objtype, sizeof(cleantype) - 1);
                    cleantype[sizeof(cleantype) - 1] = '\0';
                    char *brace = strchr(cleantype, '{');
                    if (brace) *brace = '\0';
                    for (int i = 0; i < c->structcount && !res; i++) {
                        if (strcmp(c->structs[i].name, cleantype) == 0) {
                            for (int j = 0; j < c->structs[i].fc; j++) {
                                if (strcmp(c->structs[i].fnames[j], expr->member.field) == 0) {
                                    res = StypeResolve(c, c->structs[i].ftypes[j]);
                                    break;
                                }
                            }
                        }
                    }
                }
            }
            if (!res) res = StypeInternGet(c, STYPE_UNKNOWN, "any");
            break;
        }
        case NINDEX: {
            SType *arrst = CompInferExprSType(c, expr->index.arr);
            if (arrst && arrst->kind == STYPE_ARRAY && arrst->inner) res = arrst->inner;
            else res = StypeInternGet(c, STYPE_UNKNOWN, "any");
            break;
        }
        default:
            res = StypeInternGet(c, STYPE_UNKNOWN, "any");
            break;
    }
    expr->stype = res;
    return res;
}

const char *CompInferExprType(Compiler *c, Node *expr) {
    if (!expr) return "void";
    if (c) {
        const char *raw_t = NULL;
        if (expr->type == NIDENT && expr->sval) {
            int slot = CompResolveLocal(c, expr->sval);
            if (slot >= 0 && c->current->locals[slot].typename[0]) {
                raw_t = c->current->locals[slot].typename;
            }
        } else if (expr->type == NCAST && expr->cast.targettype) {
            raw_t = expr->cast.targettype;
        }
        if (raw_t) {
            const char *resolved = CompResolveType(c, raw_t);
            if (resolved && strchr(resolved, '{')) {
                int sid = AddStr(c, resolved);
                return c->strpool[sid];
            }
        }
    }
    return LegacyTypeNameFromSType(c, CompInferExprSType(c, expr));
}

const char *CompCanonicalPrimitiveType(const char *t) {
    if (!t) return "";
    if (strcmp(t,"u8")==0||strcmp(t,"u16")==0||strcmp(t,"u32")==0||strcmp(t,"u64")==0||
        strcmp(t,"i8")==0||strcmp(t,"i16")==0||strcmp(t,"i32")==0||strcmp(t,"i64")==0||
        strcmp(t,"usize")==0||strcmp(t,"isize")==0||strcmp(t,"int")==0||strcmp(t,"long")==0||
        strcmp(t,"uint")==0||strcmp(t,"ulong")==0) return "int";
    if (strcmp(t,"f32")==0||strcmp(t,"f64")==0||strcmp(t,"float")==0||strcmp(t,"double")==0) return "float";
    if (strcmp(t,"bool")==0) return "bool";
    if (strcmp(t,"void")==0) return "void";
    return t;
}

void CompGetNodeStr(Node *n, char *buf, size_t bufsize) {
    if (!n) {
        strncpy(buf, "null", bufsize);
        return;
    }
    if (n->type == NINT) {
        snprintf(buf, bufsize, "%lld", (long long)n->ival);
    } else if (n->type == NFLOAT) {
        snprintf(buf, bufsize, "%g", n->fval);
    } else if (n->type == NBOOL) {
        strncpy(buf, n->sval, bufsize);
    } else if (n->type == NSTR) {
        snprintf(buf, bufsize, "\"%s\"", n->sval);
    } else if (n->type == NNULL) {
        CompSafeCopy(buf, bufsize, "null");
    } else if (n->type == NIDENT) {
        CompSafeCopy(buf, bufsize, n->sval);
    } else if (n->type == NBINOP) {
        char lstr[128], rstr[128];
        CompGetNodeStr(n->binop.left, lstr, sizeof(lstr));
        CompGetNodeStr(n->binop.right, rstr, sizeof(rstr));
        snprintf(buf, bufsize, "%.48s %.8s %.48s", lstr, n->binop.op ? n->binop.op : "", rstr);
    } else {
        CompSafeCopy(buf, bufsize, "?");
    }
}

int CompIsNonPrimitiveType(const char *type) {
    if (!type || type[0] == '\0') return 0;
    // extract base type for refinement checks
    char base[128];
    const char *brace = strchr(type, '{');
    if (brace) {
        int len = (int)(brace - type);
        if (len >= 128) len = 127;
        strncpy(base, type, len);
        base[len] = '\0';
    } else {
        strncpy(base, type, 127);
        base[127] = '\0';
    }
    // trim trailing whitespace
    int blen = (int)strlen(base);
    while (blen > 0 && (base[blen-1] == ' ' || base[blen-1] == '\t')) base[--blen] = '\0';
    if (strcmp(base, "any") == 0) return 0;
    const char *canon = CompCanonicalPrimitiveType(base);
    if (strcmp(canon, "int") == 0) return 0;
    if (strcmp(canon, "float") == 0) return 0;
    if (strcmp(canon, "bool") == 0) return 0;
    if (strcmp(canon, "void") == 0) return 0;
    if (strcmp(base, "string") == 0 || strcmp(base, "str") == 0) return 0;
    if (base[0] == '*') return 0;
    return 1;
}

void CompMangleTypeName(const char *type, char *dest, size_t destsize) {
    size_t d = 0;
    for (size_t s = 0; type[s] != '\0' && d + 1 < destsize; s++) {
        if (type[s] == '<') {
            dest[d++] = '_';
        } else if (type[s] == '>') {
            // skip
        } else if (type[s] == ',') {
            dest[d++] = '_';
        } else if (type[s] == ' ' || type[s] == '\t' || type[s] == '\n' || type[s] == '\r') {
            // skip whitespace
        } else {
            dest[d++] = type[s];
        }
    }
    dest[d] = '\0';
}

static void SplitTypeTopLevel(const char *type, char op, char ***parts, int *count) {
    int cap = 4;
    *parts = malloc(cap * sizeof(char*));
    *count = 0;
    
    int depth = 0;
    const char *start = type;
    const char *p = type;
    while (*p) {
        if (*p == '<' || *p == '(') depth++;
        else if (*p == '>' || *p == ')') depth--;
        else if (*p == op && depth == 0) {
            size_t len = p - start;
            char *part = malloc(len + 1);
            memcpy(part, start, len);
            part[len] = '\0';
            if (*count == cap) {
                cap *= 2;
                *parts = realloc(*parts, cap * sizeof(char*));
            }
            (*parts)[(*count)++] = part;
            start = p + 1;
        }
        p++;
    }
    size_t len = p - start;
    char *part = malloc(len + 1);
    memcpy(part, start, len);
    part[len] = '\0';
    if (*count == cap) {
        cap *= 2;
        *parts = realloc(*parts, cap * sizeof(char*));
    }
    (*parts)[(*count)++] = part;
}

void CompAppendUnionDetails(char *buf, size_t bufsize, const char *expected) {
    if (!expected) return;
    char expclean[256];
    strncpy(expclean, expected, sizeof(expclean) - 1);
    expclean[sizeof(expclean) - 1] = '\0';
    
    char **parts = NULL;
    int count = 0;
    SplitTypeTopLevel(expclean, '|', &parts, &count);
    if (count > 1) {
        char listbuf[256] = "";
        for (int i = 0; i < count; i++) {
            char *brace = strchr(parts[i], '{');
            if (brace) *brace = '\0';
            
            strncat(listbuf, parts[i], sizeof(listbuf) - strlen(listbuf) - 1);
            if (i + 1 < count) {
                strncat(listbuf, ", ", sizeof(listbuf) - strlen(listbuf) - 1);
            }
            free(parts[i]);
        }
        free(parts);
        size_t len = strlen(buf);
        snprintf(buf + len, bufsize - len, " (valid types: %s)", listbuf);
    } else {
        if (count > 0) {
            free(parts[0]);
            free(parts);
        }
    }
}

void CompWarning(Compiler *c, int line, const char *msg) {
    fprintf(stderr, "Compiler warning on line %d: %s\n", line, msg);
}

void CompSubstituteVarWithConst(Node *node, const char *varname, Node *valnode) {
    if (!node || !valnode) return;
    if (node->type == NIDENT && strcmp(node->sval, varname) == 0) {
        free(node->sval);
        node->type = valnode->type;
        if (valnode->type == NINT) {
            node->ival = valnode->ival;
        } else if (valnode->type == NFLOAT) {
            node->fval = valnode->fval;
        } else if (valnode->type == NBOOL || valnode->type == NSTR) {
            node->sval = strdup(valnode->sval);
        }
        return;
    }
    switch (node->type) {
        case NBINOP:
        case NUNOP:
            CompSubstituteVarWithConst(node->unop.operand, varname, valnode);
            break;
        case NCALL:
            CompSubstituteVarWithConst(node->call.callee, varname, valnode);
            for (int i = 0; i < node->call.argc; i++) {
                CompSubstituteVarWithConst(node->call.args[i], varname, valnode);
            }
            break;
        case NMEMBER:
            CompSubstituteVarWithConst(node->member.obj, varname, valnode);
            break;
        case NINDEX:
            CompSubstituteVarWithConst(node->index.arr, varname, valnode);
            CompSubstituteVarWithConst(node->index.idx, varname, valnode);
            break;
        default: break;
    }
}

int CompParseRefParts(const char *typename, char *basetype, char *varname, char *condstr);

static int IsRefSubType(const char *expected, const char *actual) {
    char expbase[128], expvar[128], expcond[512];
    char actbase[128], actvar[128], actcond[512];
    if (!CompParseRefParts(expected, expbase, expvar, expcond)) return 0;
    if (!CompParseRefParts(actual, actbase, actvar, actcond)) return 0;
    
    if (strcmp(expbase, actbase) != 0) return 0;
    
    int compatible = 0;
    char expop[16] = "";
    double expval = 0;
    char actop[16] = "";
    double actval = 0;
    
    char expcondclean[512];
    strcpy(expcondclean, expcond);
    char *p = expcondclean;
    while (*p == ' ' || *p == '\t') p++;
    while (isalnum((unsigned char)*p) || *p == '_') p++;
    while (*p == ' ' || *p == '\t') p++;
    char *opstart = p;
    while (*p == '>' || *p == '<' || *p == '=' || *p == '!') p++;
    int oplen = (int)(p - opstart);
    if (oplen > 0 && oplen < 16) {
        strncpy(expop, opstart, oplen);
        expop[oplen] = '\0';
    }
    while (*p == ' ' || *p == '\t') p++;
    expval = atof(p);
    
    char actcondclean[512];
    strcpy(actcondclean, actcond);
    p = actcondclean;
    while (*p == ' ' || *p == '\t') p++;
    while (isalnum((unsigned char)*p) || *p == '_') p++;
    while (*p == ' ' || *p == '\t') p++;
    opstart = p;
    while (*p == '>' || *p == '<' || *p == '=' || *p == '!') p++;
    oplen = (int)(p - opstart);
    if (oplen > 0 && oplen < 16) {
        strncpy(actop, opstart, oplen);
        actop[oplen] = '\0';
    }
    while (*p == ' ' || *p == '\t') p++;
    actval = atof(p);
    
    int expisgt = (strcmp(expop, ">") == 0 || strcmp(expop, ">=") == 0);
    int actisgt = (strcmp(actop, ">") == 0 || strcmp(actop, ">=") == 0);
    int expislt = (strcmp(expop, "<") == 0 || strcmp(expop, "<=") == 0);
    int actislt = (strcmp(actop, "<") == 0 || strcmp(actop, "<=") == 0);
    
    if (expisgt && actisgt) {
        if (actval >= expval) compatible = 1;
    } else if (expislt && actislt) {
        if (actval <= expval) compatible = 1;
    } else if (strcmp(expop, "==") == 0 && strcmp(actop, "==") == 0) {
        if (actval == expval) compatible = 1;
    }
    return compatible;
}

int CompParseRefParts(const char *typename, char *basetype, char *varname, char *condstr) {
    const char *brace = strchr(typename, '{');
    if (!brace) return 0;
    int baselen = (int)(brace - typename);
    if (baselen >= 128) baselen = 127;
    strncpy(basetype, typename, baselen);
    basetype[baselen] = '\0';
    const char *start = brace + 1;
    const char *sep = strchr(start, ':');
    if (!sep) sep = strchr(start, '|');
    if (!sep) return 0;
    int varlen = (int)(sep - start);
    if (varlen >= 128) varlen = 127;
    strncpy(varname, start, varlen);
    varname[varlen] = '\0';
    const char *condstart = sep + 1;
    int len = (int)strlen(condstart);
    if (len > 0 && condstart[len - 1] == '}') len--;
    if (len >= 512) len = 511;
    strncpy(condstr, condstart, len);
    condstr[len] = '\0';
    return 1;
}

void CompChkRefConst(Compiler *c, const char *typename, int line, Node *valnode) {
    char basetype[128], varname[128], condstr[512];
    if (!CompParseRefParts(typename, basetype, varname, condstr)) return;
    
    char *condptr = condstr;
    while (*condptr == ' ' || *condptr == '\t') condptr++;
    int clen = (int)strlen(condptr);
    while (clen > 0 && (condptr[clen-1] == ' ' || condptr[clen-1] == '\t')) condptr[--clen] = '\0';
    
    int parseerr = 0;
    Node *condast = ParseExpr(condptr, &parseerr);
    if (parseerr || !condast) {
        if (condast) NodeFree(condast);
        return;
    }
    
    if (valnode) {
        Node *folded = NodeOpt(NodeCopy(valnode));
        if (folded && (folded->type == NINT || folded->type == NFLOAT || folded->type == NBOOL || folded->type == NSTR)) {
            Node *condastcopy = NodeCopy(condast);
            CompSubstituteVarWithConst(condastcopy, varname, folded);
            Node *optimized = NodeOpt(condastcopy);
            if (optimized->type == NBOOL) {
                if (strcmp(optimized->sval, "false") == 0) {
                    char errmsg[1024];
                    snprintf(errmsg, sizeof(errmsg), "TypeError: value does not satisfy refinement condition '%s'", condptr);
                    CompError(c, line, errmsg);
                }
            }
            NodeFree(optimized);
        }
        if (folded) NodeFree(folded);
    }
    NodeFree(condast);
}

void CompEmitRefCheck(Compiler *c, const char *typename, int line, Node *valnode) {
    char basetype[128];
    char varname[128];
    char condstr[512];
    if (!CompParseRefParts(typename, basetype, varname, condstr)) {
        return;
    }
    
    char *condptr = condstr;
    while (*condptr == ' ' || *condptr == '\t') condptr++;
    int clen = (int)strlen(condptr);
    while (clen > 0 && (condptr[clen-1] == ' ' || condptr[clen-1] == '\t')) condptr[--clen] = '\0';
    
    int parseerr = 0;
    Node *condast = ParseExpr(condptr, &parseerr);
    if (parseerr || !condast) {
        CompError(c, line, "Failed to parse refinement type condition");
        if (condast) NodeFree(condast);
        return;
    }
    
    if (valnode) {
        Node *folded = NodeOpt(NodeCopy(valnode));
        if (folded && (folded->type == NINT || folded->type == NFLOAT || folded->type == NBOOL || folded->type == NSTR)) {
            Node *condastcopy = NodeCopy(condast);
            CompSubstituteVarWithConst(condastcopy, varname, folded);
            Node *optimized = NodeOpt(condastcopy);
            if (optimized->type == NBOOL) {
                if (strcmp(optimized->sval, "false") == 0) {
                    char errmsg[1024];
                    snprintf(errmsg, sizeof(errmsg), "TypeError: value does not satisfy refinement condition '%s'", condptr);
                    CompError(c, line, errmsg);
                }
                NodeFree(optimized);
                NodeFree(condast);
                NodeFree(folded);
                return;
            }
            NodeFree(optimized);
        }
        if (folded) NodeFree(folded);
    }
    
    Chunk *ch = &c->current->chunk;
    ChunkWrite(ch, OPDUP, line);
    c->current->scopedepth++;
    int slot = CompAddLocal(c, varname, 0);
    c->current->scopedepth--;
    if (slot < 0) {
        ChunkWrite(ch, OPPOP, line);
        NodeFree(condast);
        return;
    }
    ChunkWrite(ch, OPSTORE, line);
    ChunkWriteU16(ch, (uint16_t)slot, line);
    
    CompEmitExpr(c, condast);
    NodeFree(condast);
    int jumpiffalse = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
    int skipthrow = ChunkEmitJump(ch, OPJUMP, line);
    ChunkPatchJump(ch, jumpiffalse);
    char errmsg[1024];
    snprintf(errmsg, sizeof(errmsg), "DependentTypeError: value does not satisfy refinement condition '%s'", condptr);
    int msgsid = AddStr(c, errmsg);
    ChunkWrite(ch, OPPUSHSTR, line);
    ChunkWriteU16(ch, (uint16_t)msgsid, line);
    ChunkWrite(ch, OPTHROW, line);
    ChunkPatchJump(ch, skipthrow);
    c->current->localcount--;
}

static int ParseFnTypeParts(const char *fntype, char ***params, int *paramcount, char **ret) {
    if (strncmp(fntype, "fn(", 3) != 0) return 0;
    const char *p = fntype + 3;
    int cap = 4;
    *params = malloc(cap * sizeof(char*));
    *paramcount = 0;
    int depth = 0;
    const char *start = p;
    while (*p) {
        if (*p == '<' || *p == '(') depth++;
        else if (*p == '>' || *p == ')') depth--;
        
        if (depth < 0) {
            break;
        }
        if (*p == ',' && depth == 0) {
            size_t len = p - start;
            char *part = malloc(len + 1);
            memcpy(part, start, len);
            part[len] = '\0';
            if (*paramcount == cap) {
                cap *= 2;
                *params = realloc(*params, cap * sizeof(char*));
            }
            (*params)[(*paramcount)++] = part;
            start = p + 1;
        }
        p++;
    }
    if (p > start) {
        size_t len = p - start;
        char *part = malloc(len + 1);
        memcpy(part, start, len);
        part[len] = '\0';
        if (*paramcount == cap) {
            cap *= 2;
            *params = realloc(*params, cap * sizeof(char*));
        }
        (*params)[(*paramcount)++] = part;
    }
    
    if (*p == ')') p++;
    if (strncmp(p, "->", 2) == 0) {
        *ret = strdup(p + 2);
    } else {
        *ret = strdup("void");
    }
    return 1;
}

static void ParseGenericArgs(const char *typename, char ***args, int *argcount) {
    const char *start = strchr(typename, '<');
    if (!start) {
        *args = NULL;
        *argcount = 0;
        return;
    }
    start++;
    const char *end = strrchr(start, '>');
    if (!end || end <= start) {
        *args = NULL;
        *argcount = 0;
        return;
    }
    size_t len = end - start;
    char *inner = malloc(len + 1);
    strncpy(inner, start, len);
    inner[len] = '\0';
    SplitTypeTopLevel(inner, ',', args, argcount);
    free(inner);
}

const char *CompResolveType(Compiler *c, const char *typename) {
    if (!typename) return NULL;
    const char *lt = strchr(typename, '<');
    if (lt) {
        char base[128];
        size_t len = lt - typename;
        if (len >= 128) len = 127;
        strncpy(base, typename, len);
        base[len] = '\0';
        for (int i = 0; i < c->aliascount; i++) {
            if (strcmp(c->aliases[i].name, base) == 0) {
                char **targs = NULL;
                int tc = 0;
                ParseGenericArgs(typename, &targs, &tc);
                char *target = strdup(c->aliases[i].target);
                for (int k = 0; k < c->aliases[i].tpc && k < tc; k++) {
                    char *replaced = CompReplAceTypeParam(target, c->aliases[i].tparams[k], targs[k]);
                    free(target);
                    target = replaced;
                }
                const char *res = CompResolveType(c, target);
                int sid = AddStr(c, res);
                free(target);
                for (int k = 0; k < tc; k++) free(targs[k]);
                if (targs) free(targs);
                return c->strpool[sid];
            }
        }
    }
    for (int i = 0; i < c->aliascount; i++) {
        if (strcmp(c->aliases[i].name, typename) == 0) {
            if (c->aliases[i].isopaque) {
                return typename;
            }
            return CompResolveType(c, c->aliases[i].target);
        }
    }
    return typename;
}

int CompTypeNameMatches(const char *t1, const char *t2) {
    if (!t1 || !t2) return 0;
    if (strcmp(t1, t2) == 0) return 1;
    if (strcmp(CompCanonicalPrimitiveType(t1), CompCanonicalPrimitiveType(t2)) == 0) return 1;
    const char *p1 = strrchr(t1, ':');
    p1 = p1 ? p1 + 1 : t1;
    const char *p2 = strrchr(t2, ':');
    p2 = p2 ? p2 + 1 : t2;
    return strcmp(p1, p2) == 0;
}

static int TypesCompatibleInternal(Compiler *c, const char *expected, const char *actual) {
    expected = CompResolveType(c, expected);
    actual = CompResolveType(c, actual);
    if (!expected || expected[0] == '\0' || strcmp(expected, "any") == 0) return 1;
    if (!actual || actual[0] == '\0' || strcmp(actual, "any") == 0) return 1;
    if (expected[0] == '$' || actual[0] == '$') return 1;
    if (strcmp(actual, "null") == 0) return 1;

    if (strcmp(expected, "array") == 0 && (actual[0] == '(' || strncmp(actual, "Array<", 6) == 0 || actual[0] == '[')) return 1;
    if (strcmp(actual, "array") == 0 && (expected[0] == '(' || strncmp(expected, "Array<", 6) == 0 || expected[0] == '[')) return 1;
    if ((expected[0] == '[' || !strncmp(expected, "Array<", 6) || !strcmp(expected, "array")) &&
        (actual[0] == '[' || !strncmp(actual, "Array<", 6) || !strcmp(actual, "array"))) return 1;

    if (!strchr(expected, '|') && !strchr(actual, '|') && !strchr(expected, '&') && !strchr(actual, '&')) {
        const char *exp_ang = strchr(expected, '<');
        const char *act_ang = strchr(actual, '<');
        if (exp_ang && !act_ang) {
            char base[128];
            size_t blen = (size_t)(exp_ang - expected);
            while (blen > 0 && (expected[blen - 1] == ' ' || expected[blen - 1] == '\t')) blen--;
            if (blen >= sizeof(base)) blen = sizeof(base) - 1;
            strncpy(base, expected, blen);
            base[blen] = '\0';
            if (CompTypeNameMatches(base, actual)) return 1;
        } else if (act_ang && !exp_ang) {
            char base[128];
            size_t blen = (size_t)(act_ang - actual);
            while (blen > 0 && (actual[blen - 1] == ' ' || actual[blen - 1] == '\t')) blen--;
            if (blen >= sizeof(base)) blen = sizeof(base) - 1;
            strncpy(base, actual, blen);
            base[blen] = '\0';
            if (CompTypeNameMatches(expected, base)) return 1;
        }
    }

    if (expected[0] == '(' && expected[strlen(expected) - 1] == ')' &&
        actual[0] == '(' && actual[strlen(actual) - 1] == ')') {
        char expinner[256];
        char actinner[256];
        size_t explen = strlen(expected);
        size_t actlen = strlen(actual);
        if (explen > 2 && actlen > 2) {
            strncpy(expinner, expected + 1, explen - 2);
            expinner[explen - 2] = '\0';
            strncpy(actinner, actual + 1, actlen - 2);
            actinner[actlen - 2] = '\0';
            
            char **expparts = NULL;
            int expcount = 0;
            SplitTypeTopLevel(expinner, ',', &expparts, &expcount);
            
            char **actparts = NULL;
            int actcount = 0;
            SplitTypeTopLevel(actinner, ',', &actparts, &actcount);
            
            int match = 1;
            if (expcount == actcount) {
                for (int i = 0; i < expcount; i++) {
                    if (!TypesCompatibleInternal(c, expparts[i], actparts[i])) {
                        match = 0;
                        break;
                    }
                }
            } else {
                match = 0;
            }
            
            for (int i = 0; i < expcount; i++) free(expparts[i]);
            free(expparts);
            for (int i = 0; i < actcount; i++) free(actparts[i]);
            free(actparts);
            
            if (match) return 1;
            return 0;
        }
    }
    
    if (strchr(expected, '{') || strchr(actual, '{')) {
        char expclean[256];
        char actclean[256];
        strncpy(expclean, expected, sizeof(expclean) - 1);
        expclean[sizeof(expclean) - 1] = '\0';
        char *brace = strchr(expclean, '{');
        if (brace) *brace = '\0';
        
        strncpy(actclean, actual, sizeof(actclean) - 1);
        actclean[sizeof(actclean) - 1] = '\0';
        brace = strchr(actclean, '{');
        if (brace) *brace = '\0';
        
        if (!TypesCompatibleInternal(c, expclean, actclean)) {
            return 0;
        }
        
        if (strchr(expected, '{')) {
            if (strchr(actual, '{')) {
                return IsRefSubType(expected, actual);
            } else {
                return 1;
            }
        }
        return 1;
    }
    
    char expclean[256];
    char actclean[256];
    strncpy(expclean, expected, sizeof(expclean) - 1);
    expclean[sizeof(expclean) - 1] = '\0';
    char *brace = strchr(expclean, '{');
    if (brace) *brace = '\0';

    strncpy(actclean, actual, sizeof(actclean) - 1);
    actclean[sizeof(actclean) - 1] = '\0';
    brace = strchr(actclean, '{');
    if (brace) *brace = '\0';

    char expmangled[256];
    char actmangled[256];
    CompMangleTypeName(expclean, expmangled, sizeof(expmangled));
    CompMangleTypeName(actclean, actmangled, sizeof(actmangled));
    
    const char *exp_eff = expmangled;
    if (strncmp(exp_eff, "dyn", 3) == 0 && exp_eff[3] >= 'A' && exp_eff[3] <= 'Z') exp_eff += 3;
    const char *act_eff = actmangled;
    if (strncmp(act_eff, "dyn", 3) == 0 && act_eff[3] >= 'A' && act_eff[3] <= 'Z') act_eff += 3;

    if (CompTypeNameMatches(expmangled, actmangled)) return 1;
    if (CompTypeNameMatches(exp_eff, act_eff)) return 1;

    for (int i = 0; i < c->enumcount; i++) {
        size_t elen = strlen(c->enums[i].name);
        if (strncmp(expmangled, c->enums[i].name, elen) == 0 &&
            (expmangled[elen] == '_' || expmangled[elen] == '\0') &&
            strcmp(actmangled, c->enums[i].name) == 0) {
            return 1;
        }
        if (strncmp(actmangled, c->enums[i].name, elen) == 0 &&
            (actmangled[elen] == '_' || actmangled[elen] == '\0') &&
            strcmp(expmangled, c->enums[i].name) == 0) {
            return 1;
        }
    }
    
    if (strchr(expmangled, '|')) {
        char **parts = NULL;
        int count = 0;
        SplitTypeTopLevel(expmangled, '|', &parts, &count);
        int match = 0;
        for (int i = 0; i < count; i++) {
            if (TypesCompatibleInternal(c, parts[i], actmangled)) {
                match = 1;
                break;
            }
        }
        for (int i = 0; i < count; i++) free(parts[i]);
        free(parts);
        if (match) return 1;
    }
    
    if (strchr(actmangled, '|')) {
        char **parts = NULL;
        int count = 0;
        SplitTypeTopLevel(actmangled, '|', &parts, &count);
        int allmatch = 1;
        for (int i = 0; i < count; i++) {
            if (!TypesCompatibleInternal(c, expmangled, parts[i])) {
                allmatch = 0;
                break;
            }
        }
        for (int i = 0; i < count; i++) free(parts[i]);
        free(parts);
        if (allmatch) return 1;
        return 0;
    }
    
    if (strchr(expmangled, '&')) {
        char **parts = NULL;
        int count = 0;
        SplitTypeTopLevel(expmangled, '&', &parts, &count);
        int allmatch = 1;
        for (int i = 0; i < count; i++) {
            if (!TypesCompatibleInternal(c, parts[i], actmangled)) {
                allmatch = 0;
                break;
            }
        }
        for (int i = 0; i < count; i++) free(parts[i]);
        free(parts);
        return allmatch;
    }
    
    if (strchr(actmangled, '&')) {
        char **parts = NULL;
        int count = 0;
        SplitTypeTopLevel(actmangled, '&', &parts, &count);
        int match = 0;
        for (int i = 0; i < count; i++) {
            if (TypesCompatibleInternal(c, expmangled, parts[i])) {
                match = 1;
                break;
            }
        }
        for (int i = 0; i < count; i++) free(parts[i]);
        free(parts);
        if (match) return 1;
    }
    
    if (strncmp(expmangled, "fn(", 3) == 0 && strncmp(actmangled, "fn(", 3) == 0) {
        char **expparams = NULL;
        int expparamcount = 0;
        char *expret = NULL;
        char **actparams = NULL;
        int actparamcount = 0;
        char *actret = NULL;
        
        int expok = ParseFnTypeParts(expmangled, &expparams, &expparamcount, &expret);
        int actok = ParseFnTypeParts(actmangled, &actparams, &actparamcount, &actret);
        
        int match = 0;
        if (expok && actok && expparamcount == actparamcount) {
            match = 1;
            for (int i = 0; i < expparamcount; i++) {
                if (!TypesCompatibleInternal(c, actparams[i], expparams[i])) {
                    match = 0;
                    break;
                }
            }
            if (match) {
                if (!TypesCompatibleInternal(c, expret, actret)) {
                    match = 0;
                }
            }
        }
        
        if (expok) {
            for (int i = 0; i < expparamcount; i++) free(expparams[i]);
            free(expparams);
            free(expret);
        }
        if (actok) {
            for (int i = 0; i < actparamcount; i++) free(actparams[i]);
            free(actparams);
            free(actret);
        }
        return match;
    }
    
    int intfidx = -1;
    for (int i = 0; i < c->interfacecount; i++) {
        if (strcmp(c->interfaces[i].name, expmangled) == 0 || strcmp(c->interfaces[i].name, exp_eff) == 0) {
            intfidx = i;
            break;
        }
    }
    
    if (intfidx >= 0) {
        int structidx = -1;
        for (int i = 0; i < c->structcount; i++) {
            if (strcmp(c->structs[i].name, actmangled) == 0 || strcmp(c->structs[i].name, act_eff) == 0) {
                structidx = i;
                break;
            }
        }
        
        if (structidx >= 0) {
            for (int j = 0; j < c->structs[structidx].ic; j++) {
                if (strcmp(c->structs[structidx].interfaces[j], expmangled) == 0 ||
                    strcmp(c->structs[structidx].interfaces[j], exp_eff) == 0) {
                    return 1;
                }
            }
            CompilerInterface *intf = &c->interfaces[intfidx];
            CompilerStruct *str = &c->structs[structidx];
            
            char *resolvedassoc[32] = {NULL};
            for (int i = 0; i < intf->assoccount && i < 32; i++) {
                for (int m = 0; m < intf->count; m++) {
                    int foundsf = -1;
                    for (int sfield = 0; sfield < str->fc; sfield++) {
                        if (strcmp(str->fnames[sfield], intf->fnames[m]) == 0) {
                            foundsf = sfield;
                            break;
                        }
                    }
                    if (foundsf >= 0) {
                        char **sparams = NULL;
                        int sparamcount = 0;
                        char *sret = NULL;
                        if (ParseFnTypeParts(str->ftypes[foundsf], &sparams, &sparamcount, &sret)) {
                            if (strcmp(intf->rettypes[m], intf->assoctypes[i]) == 0) {
                                resolvedassoc[i] = strdup(sret);
                            }
                            for (int k = 0; k < intf->paramcounts[m] && k < sparamcount; k++) {
                                if (strcmp(intf->paramtypes[m][k], intf->assoctypes[i]) == 0) {
                                    resolvedassoc[i] = strdup(sparams[k]);
                                }
                            }
                            for (int k = 0; k < sparamcount; k++) free(sparams[k]);
                            free(sparams);
                            free(sret);
                        }
                    }
                    if (resolvedassoc[i]) break;
                }
            }

            int allmethodsok = 1;
            for (int i = 0; i < intf->count; i++) {
                int foundfield = 0;
                for (int j = 0; j < str->fc; j++) {
                    if (strcmp(str->fnames[j], intf->fnames[i]) == 0) {
                        foundfield = 1;
                        char expectedsig[512];
                        strcpy(expectedsig, "fn(");
                        for (int k = 0; k < intf->paramcounts[i]; k++) {
                            const char *ptype = intf->paramtypes[i][k];
                            for (int a = 0; a < intf->assoccount && a < 32; a++) {
                                if (resolvedassoc[a] && strcmp(ptype, intf->assoctypes[a]) == 0) {
                                    ptype = resolvedassoc[a];
                                    break;
                                }
                            }
                            strcat(expectedsig, ptype);
                            if (k + 1 < intf->paramcounts[i]) {
                                strcat(expectedsig, ",");
                            }
                        }
                        strcat(expectedsig, ")->");
                        const char *rtype = intf->rettypes[i];
                        for (int a = 0; a < intf->assoccount && a < 32; a++) {
                            if (resolvedassoc[a] && strcmp(rtype, intf->assoctypes[a]) == 0) {
                                rtype = resolvedassoc[a];
                                break;
                            }
                        }
                        strcat(expectedsig, rtype);
                        
                        if (!TypesCompatibleInternal(c, expectedsig, str->ftypes[j])) {
                            allmethodsok = 0;
                        }
                        break;
                    }
                }
                if (!foundfield) {
                    allmethodsok = 0;
                }
                if (!allmethodsok) break;
            }
            
            for (int a = 0; a < intf->assoccount && a < 32; a++) {
                if (resolvedassoc[a]) free(resolvedassoc[a]);
            }
            return allmethodsok;
        }
        return 0;
    }
    
    return strcmp(expmangled, actmangled) == 0;
}

int CompTypesCompatibleSType(Compiler *c, SType *expected, SType *actual) {
    return StypeIsCompatible(c, expected, actual);
}

int CompTypesCompatible(Compiler *c, const char *expected, const char *actual) {
    expected = CompResolveType(c, expected);
    actual = CompResolveType(c, actual);
    if (expected && actual && !strchr(expected, '{') && !strchr(actual, '{')) {
        SType *est = StypeResolve(c, expected);
        SType *ast = StypeResolve(c, actual);
        if (est && ast && est->kind == STYPE_ARRAY && ast->kind == STYPE_ARRAY) {
            return StypeIsCompatible(c, est, ast);
        }
        if (StypeIsCompatible(c, est, ast)) return 1;
    }
    return TypesCompatibleInternal(c, expected, actual);
}

