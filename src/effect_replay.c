// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "value.h"
#include "effect_replay.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *CapStrdup(const char *s) {
  if (!s)
    return NULL;
  size_t n = strlen(s);
  char *p = (char *)malloc(n + 1);
  if (p)
    memcpy(p, s, n + 1);
  return p;
}

AksEffectCapsule *AksCapsuleCreate(int timeline_id) {
  AksEffectCapsule *c = (AksEffectCapsule *)calloc(1, sizeof(AksEffectCapsule));
  if (!c)
    return NULL;
  c->timeline_id = timeline_id;
  c->parent_timeline_id = -1;
  c->fork_split_idx = -1;
  c->recording = 1;
  return c;
}

void AksCapsuleFree(AksEffectCapsule *cap) {
  if (!cap)
    return;
  for (int i = 0; i < cap->count; i++) {
    free(cap->events[i].sval);
  }
  free(cap->events);
  free(cap);
}

static AksEffectEvent *PushEvt(AksEffectCapsule *cap, AksEffectEvtKind kind,
                               const char *op, int line, AksCapsuleValKind vk) {
  if (!cap)
    return NULL;
  if (cap->count >= cap->cap) {
    int nc = cap->cap ? cap->cap * 2 : 32;
    AksEffectEvent *ne = (AksEffectEvent *)realloc(
        cap->events, (size_t)nc * sizeof(AksEffectEvent));
    if (!ne)
      return NULL;
    cap->events = ne;
    cap->cap = nc;
  }
  AksEffectEvent *e = &cap->events[cap->count];
  memset(e, 0, sizeof(*e));
  e->seq = (uint64_t)cap->count;
  e->kind = kind;
  e->val_kind = vk;
  e->line = line;
  if (op) {
    snprintf(e->op_name, sizeof(e->op_name), "%.63s", op);
  }
  cap->count++;
  return e;
}

int AksCapsuleRecordInt(AksEffectCapsule *cap, AksEffectEvtKind kind,
                        const char *op, int line, int64_t v) {
  AksEffectEvent *e = PushEvt(cap, kind, op, line, AKS_CAP_INT);
  if (!e)
    return -1;
  e->ival = v;
  return (int)e->seq;
}

int AksCapsuleRecordFloat(AksEffectCapsule *cap, AksEffectEvtKind kind,
                          const char *op, int line, double v) {
  AksEffectEvent *e = PushEvt(cap, kind, op, line, AKS_CAP_FLOAT);
  if (!e)
    return -1;
  e->fval = v;
  return (int)e->seq;
}

int AksCapsuleRecordStr(AksEffectCapsule *cap, AksEffectEvtKind kind,
                        const char *op, int line, const char *v) {
  AksEffectEvent *e = PushEvt(cap, kind, op, line, AKS_CAP_STR);
  if (!e)
    return -1;
  e->sval = v ? CapStrdup(v) : NULL;
  return (int)e->seq;
}

void AksCapsuleRewind(AksEffectCapsule *cap, int index) {
  if (!cap)
    return;
  if (index < 0)
    index = 0;
  if (index > cap->count)
    index = cap->count;
  cap->cursor = index;
  cap->replaying = 1;
}

int AksCapsuleReplayNextInt(AksEffectCapsule *cap, int64_t *out_v) {
  if (!cap || cap->cursor < 0 || cap->cursor >= cap->count)
    return 0;
  const AksEffectEvent *e = &cap->events[cap->cursor++];
  if (out_v)
    *out_v = e->ival;
  return 1;
}

int AksCapsuleReplayNextFloat(AksEffectCapsule *cap, double *out_v) {
  if (!cap || cap->cursor < 0 || cap->cursor >= cap->count)
    return 0;
  const AksEffectEvent *e = &cap->events[cap->cursor++];
  if (out_v)
    *out_v = e->fval;
  return 1;
}

int AksCapsuleReplayNextStr(AksEffectCapsule *cap, const char **out_s) {
  if (!cap || cap->cursor < 0 || cap->cursor >= cap->count)
    return 0;
  const AksEffectEvent *e = &cap->events[cap->cursor++];
  if (out_s)
    *out_s = e->sval ? e->sval : "";
  return 1;
}

AksEffectCapsule *AksCapsuleForkAt(const AksEffectCapsule *src, int split_idx,
                                   int new_timeline_id, int64_t override_ival) {
  if (!src || split_idx < 0 || split_idx >= src->count)
    return NULL;
  AksEffectCapsule *fork = AksCapsuleCreate(new_timeline_id);
  if (!fork)
    return NULL;
  fork->parent_timeline_id = src->timeline_id;
  fork->fork_split_idx = split_idx;
  fork->recording = 1;

  for (int i = 0; i <= split_idx; i++) {
    const AksEffectEvent *se = &src->events[i];
    int64_t iv = (i == split_idx) ? override_ival : se->ival;
    if (se->val_kind == AKS_CAP_FLOAT && i != split_idx) {
      AksCapsuleRecordFloat(fork, se->kind, se->op_name, se->line, se->fval);
    } else if (se->val_kind == AKS_CAP_STR && i != split_idx) {
      AksCapsuleRecordStr(fork, se->kind, se->op_name, se->line, se->sval);
    } else {
      AksCapsuleRecordInt(fork, se->kind, se->op_name, se->line, iv);
    }
  }
  return fork;
}

int AksCapsuleSave(const AksEffectCapsule *cap, const char *path) {
  if (!cap || !path)
    return 0;
  FILE *f = fopen(path, "wb");
  if (!f)
    return 0;
  const char magic[8] = {'A', 'K', 'S', 'C', 'A', 'P', '0', '1'};
  int32_t hdr[4] = {cap->timeline_id, cap->parent_timeline_id,
                    cap->fork_split_idx, cap->count};
  fwrite(magic, 1, 8, f);
  fwrite(hdr, sizeof(int32_t), 4, f);
  for (int i = 0; i < cap->count; i++) {
    const AksEffectEvent *e = &cap->events[i];
    int32_t meta[4] = {(int32_t)e->kind, (int32_t)e->val_kind, (int32_t)e->line,
                       e->sval ? (int32_t)strlen(e->sval) : 0};
    fwrite(meta, sizeof(int32_t), 4, f);
    fwrite(&e->ival, sizeof(int64_t), 1, f);
    fwrite(&e->fval, sizeof(double), 1, f);
    fwrite(e->op_name, 1, 64, f);
    if (meta[3] > 0 && e->sval)
      fwrite(e->sval, 1, (size_t)meta[3], f);
  }
  fclose(f);
  return 1;
}

AksEffectCapsule *AksCapsuleLoad(const char *path) {
  if (!path)
    return NULL;
  FILE *f = fopen(path, "rb");
  if (!f)
    return NULL;
  char magic[8] = {0};
  int32_t hdr[4] = {0};
  if (fread(magic, 1, 8, f) != 8 || memcmp(magic, "AKSCAP01", 8) != 0 ||
      fread(hdr, sizeof(int32_t), 4, f) != 4 || hdr[3] < 0 ||
      hdr[3] > 1000000) {
    fclose(f);
    return NULL;
  }
  AksEffectCapsule *cap = AksCapsuleCreate(hdr[0]);
  if (!cap) {
    fclose(f);
    return NULL;
  }
  cap->parent_timeline_id = hdr[1];
  cap->fork_split_idx = hdr[2];
  int count = hdr[3];
  for (int i = 0; i < count; i++) {
    int32_t meta[4] = {0};
    int64_t iv = 0;
    double fv = 0.0;
    char op[64] = {0};
    if (fread(meta, sizeof(int32_t), 4, f) != 4 ||
        fread(&iv, sizeof(int64_t), 1, f) != 1 ||
        fread(&fv, sizeof(double), 1, f) != 1 || fread(op, 1, 64, f) != 64) {
      AksCapsuleFree(cap);
      fclose(f);
      return NULL;
    }
    char *sv = NULL;
    if (meta[3] > 0 && meta[3] < (1 << 20)) {
      sv = (char *)malloc((size_t)meta[3] + 1);
      if (!sv || fread(sv, 1, (size_t)meta[3], f) != (size_t)meta[3]) {
        free(sv);
        AksCapsuleFree(cap);
        fclose(f);
        return NULL;
      }
      sv[meta[3]] = '\0';
    }
    AksEffectEvent *e = PushEvt(cap, (AksEffectEvtKind)meta[0], op, meta[2],
                                (AksCapsuleValKind)meta[1]);
    if (e) {
      e->ival = iv;
      e->fval = fv;
      e->sval = sv;
    } else {
      free(sv);
    }
  }
  fclose(f);
  return cap;
}

AksTimelineDiff AksCapsuleCompare(const AksEffectCapsule *a,
                                  const AksEffectCapsule *b) {
  AksTimelineDiff d;
  d.first_diff_idx = -1;
  d.diff_count = 0;
  d.len_a = a ? a->count : 0;
  d.len_b = b ? b->count : 0;
  int mn = (d.len_a < d.len_b) ? d.len_a : d.len_b;
  for (int i = 0; i < mn; i++) {
    const AksEffectEvent *ea = &a->events[i];
    const AksEffectEvent *eb = &b->events[i];
    int same = (ea->kind == eb->kind && ea->val_kind == eb->val_kind &&
                ea->ival == eb->ival && ea->fval == eb->fval &&
                strcmp(ea->op_name, eb->op_name) == 0);
    if (same && ea->sval && eb->sval)
      same = (strcmp(ea->sval, eb->sval) == 0);
    else if (same && (ea->sval != NULL || eb->sval != NULL))
      same = 0;
    if (!same) {
      if (d.first_diff_idx < 0)
        d.first_diff_idx = i;
      d.diff_count++;
    }
  }
  if (d.len_a != d.len_b) {
    if (d.first_diff_idx < 0)
      d.first_diff_idx = mn;
    int extra = (d.len_a > d.len_b) ? (d.len_a - d.len_b) : (d.len_b - d.len_a);
    d.diff_count += extra;
  }
  return d;
}

int AksTaskReplayInt(void *active_cap, int cap_mode, AksEffectEvtKind kind, int64_t *out_v) {
    AksEffectCapsule *cap = (AksEffectCapsule *)active_cap;
    if (!cap || cap_mode != 2 || cap->cursor < 0 || cap->cursor >= cap->count) return 0;
    if (cap->events[cap->cursor].kind != kind) return 0;
    return AksCapsuleReplayNextInt(cap, out_v);
}

void AksTaskRecordInt(void *active_cap, int cap_mode, AksEffectEvtKind kind, const char *op, int64_t v) {
    AksEffectCapsule *cap = (AksEffectCapsule *)active_cap;
    if (cap && cap_mode == 1) AksCapsuleRecordInt(cap, kind, op, 0, v);
}

int AksTaskReplayFloat(void *active_cap, int cap_mode, AksEffectEvtKind kind, double *out_v) {
    AksEffectCapsule *cap = (AksEffectCapsule *)active_cap;
    if (!cap || cap_mode != 2 || cap->cursor < 0 || cap->cursor >= cap->count) return 0;
    if (cap->events[cap->cursor].kind != kind) return 0;
    return AksCapsuleReplayNextFloat(cap, out_v);
}

void AksTaskRecordFloat(void *active_cap, int cap_mode, AksEffectEvtKind kind, const char *op, double v) {
    AksEffectCapsule *cap = (AksEffectCapsule *)active_cap;
    if (cap && cap_mode == 1) AksCapsuleRecordFloat(cap, kind, op, 0, v);
}

int AksTaskReplayStr(void *active_cap, int cap_mode, AksEffectEvtKind kind, const char **out_s) {
    AksEffectCapsule *cap = (AksEffectCapsule *)active_cap;
    if (!cap || cap_mode != 2 || cap->cursor < 0 || cap->cursor >= cap->count) return 0;
    if (cap->events[cap->cursor].kind != kind) return 0;
    const AksEffectEvent *e = &cap->events[cap->cursor++];
    if (out_s) *out_s = e->sval; /* preserves NULL vs "" */
    return 1;
}

void AksTaskRecordStr(void *active_cap, int cap_mode, AksEffectEvtKind kind, const char *op, const char *s) {
    AksEffectCapsule *cap = (AksEffectCapsule *)active_cap;
    if (cap && cap_mode == 1) AksCapsuleRecordStr(cap, kind, op, 0, s);
}
