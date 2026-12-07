// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef CRDT_FABRIC_H
#define CRDT_FABRIC_H

#include <stddef.h>
#include <stdint.h>

#define CRDT_MAX_REPLICAS 16
#define CRDT_MAX_OR_DOTS  128
#define CRDT_MAX_MAP_KEYS 64

typedef struct {
    char elem[48];
    uint32_t replica_id;
    uint64_t seq;
    int removed;
} CrdtOrDot;

typedef struct {
    char key[48];
    char val[64];
    uint64_t ts;
    uint32_t replica_id;
} CrdtLwwEntry;

typedef struct {
    uint32_t self_id;
    uint64_t local_seq;
    uint64_t p_vec[CRDT_MAX_REPLICAS];
    uint64_t n_vec[CRDT_MAX_REPLICAS];
    CrdtOrDot dots[CRDT_MAX_OR_DOTS];
    int dot_count;
    CrdtLwwEntry maps[CRDT_MAX_MAP_KEYS];
    int map_count;
} AksCrdtReplica;

void AksCrdtInit(AksCrdtReplica *rep, uint32_t replica_id);

/* Monotonic PN-Counter */
void AksCrdtCounterAdd(AksCrdtReplica *rep, int64_t delta);
int64_t AksCrdtCounterValue(const AksCrdtReplica *rep);

/* Add-Wins Observed-Remove Set */
int AksCrdtSetAdd(AksCrdtReplica *rep, const char *elem);
int AksCrdtSetRemove(AksCrdtReplica *rep, const char *elem);
int AksCrdtSetContains(const AksCrdtReplica *rep, const char *elem);
int AksCrdtSetCount(const AksCrdtReplica *rep);

/* Last-Writer-Wins Register Map (HLC timestamp + replica tie-break) */
int AksCrdtMapPut(AksCrdtReplica *rep, const char *key, const char *val, uint64_t ts);
const char *AksCrdtMapGet(const AksCrdtReplica *rep, const char *key);

/* Associative, commutative, idempotent join/merge + canonical binary delta serialization */
int AksCrdtMerge(AksCrdtReplica *dst, const AksCrdtReplica *src);
int AksCrdtSerialize(const AksCrdtReplica *rep, uint8_t **out_bytes, size_t *out_len);
int AksCrdtMergeBytes(AksCrdtReplica *dst, const uint8_t *bytes, size_t len);
void AksCrdtStateHash(const AksCrdtReplica *rep, char out_hex[65]);

#endif
