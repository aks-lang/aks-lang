// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef MEDIA_PROVENANCE_H
#define MEDIA_PROVENANCE_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int verified;
    uint32_t chunk_size;
    uint32_t num_chunks;
    uint32_t unredacted_chunks;
    uint32_t redacted_chunks;
    uint64_t capture_seq;
    int64_t  timestamp_ms;
    char     media_kind[16];
    char     root_hex[65];
    char     pubkey_hex[65];
} ProvenanceReport;

/* Computes domain-separated Blake2b Merkle tree over data chunks and signs
 * the immutable provenance manifest (AKSPRV01) with Ed25519. */
int AksProvenanceSign(const uint8_t *data, size_t data_len,
                      uint32_t chunk_size, uint64_t capture_seq,
                      const char *media_kind,
                      uint8_t **out_seal, size_t *out_seal_len,
                      ProvenanceReport *report_out);

/* Produces a selectively redacted copy of data (zeroing declared sensitive chunks) plus an
 * updated AKSPRV01 manifest carrying committed leaf hashes only for redacted indices. */
int AksProvenanceRedact(const uint8_t *orig_data, size_t data_len,
                        const uint8_t *orig_seal, size_t orig_seal_len,
                        const uint32_t *redact_indices, size_t redact_count,
                        uint8_t **out_redacted_data,
                        uint8_t **out_redacted_seal, size_t *out_redacted_seal_len);

/* Verifies Ed25519 signature + full Merkle root integrity of original or selectively
 * redacted buffers. Any bit flip in unredacted chunks or forged manifest fails. */
int AksProvenanceVerify(const uint8_t *data, size_t data_len,
                        const uint8_t *seal, size_t seal_len,
                        ProvenanceReport *report_out);

#endif
