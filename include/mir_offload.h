// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef MIR_OFFLOAD_H
#define MIR_OFFLOAD_H

#include "aksmir.h"
#include "compiler.h"
#include <stddef.h>
#include <stdint.h>

typedef enum {
    AKS_OFFLOAD_CPU_SCALAR = 0,
    AKS_OFFLOAD_CPU_SIMD_JIT = 1,
    AKS_OFFLOAD_GPU_SPIRV = 2
} AksOffloadTarget;

typedef struct {
    int has_loop;
    int pure_kernel;
    int alu_ops;
    int mem_ops;
    double arithmetic_intensity;
    int64_t estimated_trips;
    AksOffloadTarget recommended;
    int vk_loader_present;
    int vk_device_count;
    int vk_shader_validated;
    int vk_compute_executed;
    char device_name[128];
    uint32_t spirv_magic;
    size_t spirv_bytes;
} MIROffloadReport;

int MIRAnalyzeOffloadKernel(const MIRModule *m, const char *fn_name,
                            int64_t trip_estimate, MIROffloadReport *report_out);
int MIRMaterializeOffloadKernel(Compiler *c, Node *program, const char *fn_name,
                                const char *spv_path, const char *mlir_path,
                                int64_t trip_estimate, MIROffloadReport *report_out);
int AksProbeVulkanRuntime(const uint32_t *spirv_words, size_t word_count,
                          MIROffloadReport *report_out);
int AksVulkanDispatchI32(const uint32_t *spirv_words, size_t word_count,
                         int32_t *host_buf, size_t elem_count,
                         uint32_t groups_x, MIROffloadReport *report_out);

#endif
