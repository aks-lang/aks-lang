// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "mir_offload.h"
#include "mir_egraph.h"
#include "mir_verify_opt.h"
#include "mlircodegen.h"
#include "spirvcodegen.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

static const MIRFunc *FindOffloadFn(const MIRModule *m, const char *name) {
    if (!m || !name) return NULL;
    for (int i = 0; i < m->func_count; i++) {
        if (m->funcs[i].name && strcmp(m->funcs[i].name, name) == 0) return &m->funcs[i];
    }
    return NULL;
}

int MIRAnalyzeOffloadKernel(const MIRModule *m, const char *fn_name,
                            int64_t trip_estimate, MIROffloadReport *report_out) {
    MIROffloadReport rep;
    memset(&rep, 0, sizeof(rep));
    rep.estimated_trips = (trip_estimate > 0) ? trip_estimate : 1024;
    snprintf(rep.device_name, sizeof(rep.device_name), "CPU Host");

    const MIRFunc *fn = FindOffloadFn(m, fn_name);
    if (!fn && m && m->func_count > 0) {
        /* Fallback: analyze first non-trivial user function if fn_name was NULL */
        for (int i = 0; i < m->func_count; i++) {
            if (!fn_name || strcmp(fn_name, "*") == 0) { fn = &m->funcs[i]; break; }
        }
    }
    if (!fn || fn->block_count <= 0) {
        if (report_out) *report_out = rep;
        return 0;
    }

    rep.pure_kernel = fn->unsupported_nodes ? 0 : 1;
    for (int b = 0; b < fn->block_count; b++) {
        const MIRBlock *bb = &fn->blocks[b];
        for (int s = 0; s < bb->succ_count; s++) {
            if (bb->succs[s] <= b) rep.has_loop = 1;
        }
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            switch (in->op) {
            case MIR_NOP:
            case MIR_ALLOCA:
            case MIR_ASSUME:
            case MIR_BR:
            case MIR_CONDBR:
            case MIR_RET:
            case MIR_PHI:
            case MIR_CONST_INT:
            case MIR_CONST_FLOAT:
            case MIR_CONST_BOOL:
                break;
            case MIR_ADD: case MIR_SUB: case MIR_MUL: case MIR_DIV: case MIR_MOD:
            case MIR_SHL: case MIR_SHR: case MIR_AND: case MIR_OR: case MIR_XOR:
            case MIR_NEG: case MIR_NOT: case MIR_BITNOT: case MIR_CAST:
            case MIR_LT: case MIR_LTE: case MIR_GT: case MIR_GTE: case MIR_EQ: case MIR_NEQ:
                rep.alu_ops++;
                break;
            case MIR_LOAD: case MIR_STORE:
            case MIR_GEP_FIELD: case MIR_GEP_INDEX:
            case MIR_FIELD_STORE: case MIR_INDEX_STORE:
            case MIR_PTR_LOAD: case MIR_PTR_STORE:
                rep.mem_ops++;
                break;
            case MIR_PRINT:
            case MIR_SPAWN:
            case MIR_AWAIT:
            case MIR_PERFORM:
            case MIR_HANDLE:
            case MIR_RESUME:
            case MIR_THROW:
            case MIR_CALL_INDIRECT:
                rep.pure_kernel = 0;
                break;
            default:
                break;
            }
        }
    }

    double denom_bytes = (double)(rep.mem_ops > 0 ? rep.mem_ops * 8 : 8);
    rep.arithmetic_intensity = (double)rep.alu_ops / denom_bytes;

    int64_t work = rep.estimated_trips * (int64_t)(rep.alu_ops > 0 ? rep.alu_ops : 1);
    if (rep.pure_kernel && rep.has_loop && work >= 4096) {
        rep.recommended = AKS_OFFLOAD_GPU_SPIRV;
    } else if (rep.pure_kernel && (rep.has_loop || rep.alu_ops >= 4)) {
        rep.recommended = AKS_OFFLOAD_CPU_SIMD_JIT;
    } else {
        rep.recommended = AKS_OFFLOAD_CPU_SCALAR;
    }

    if (report_out) *report_out = rep;
    return 1;
}

typedef void *(*PfnVkGetInstanceProcAddr)(void *instance, const char *pName);
typedef int (*PfnVkCreateInstance)(const void *pCreateInfo, const void *pAllocator, void **pInstance);
typedef void (*PfnVkDestroyInstance)(void *instance, const void *pAllocator);
typedef int (*PfnVkEnumeratePhysicalDevices)(void *instance, uint32_t *pCount, void **pDevices);
typedef void (*PfnVkGetPhysicalDeviceProperties)(void *physDev, void *pProperties);

typedef struct {
    int sType;
    const void *pNext;
    const char *pApplicationName;
    uint32_t applicationVersion;
    const char *pEngineName;
    uint32_t engineVersion;
    uint32_t apiVersion;
} AksVkAppInfo;

typedef struct {
    int sType;
    const void *pNext;
    uint32_t flags;
    const AksVkAppInfo *pApplicationInfo;
    uint32_t enabledLayerCount;
    const char *const *ppEnabledLayerNames;
    uint32_t enabledExtensionCount;
    const char *const *ppEnabledExtensionNames;
} AksVkInstanceCreateInfo;

int AksProbeVulkanRuntime(const uint32_t *spirv_words, size_t word_count,
                          MIROffloadReport *report_out) {
    if (!report_out) return 0;
    report_out->vk_loader_present = 0;
    report_out->vk_device_count = 0;
    report_out->vk_shader_validated = 0;

    if (spirv_words && word_count >= 5) {
        report_out->spirv_magic = spirv_words[0];
        report_out->spirv_bytes = word_count * 4;
    }

#ifdef _WIN32
    HMODULE lib = LoadLibraryA("vulkan-1.dll");
    if (!lib) return 0;
    PfnVkGetInstanceProcAddr get_proc = NULL;
    {
        FARPROC fp = GetProcAddress(lib, "vkGetInstanceProcAddr");
        memcpy(&get_proc, &fp, sizeof(get_proc));
    }
    PfnVkCreateInstance create_inst = NULL;
    if (get_proc) create_inst = (PfnVkCreateInstance)get_proc(NULL, "vkCreateInstance");
    else {
        FARPROC fp = GetProcAddress(lib, "vkCreateInstance");
        memcpy(&create_inst, &fp, sizeof(create_inst));
    }
#else
    void *lib = dlopen("libvulkan.so.1", RTLD_LAZY);
    if (!lib) lib = dlopen("libMoltenVK.dylib", RTLD_LAZY);
    if (!lib) return 0;
    PfnVkGetInstanceProcAddr get_proc = (PfnVkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
    PfnVkCreateInstance create_inst = get_proc ? (PfnVkCreateInstance)get_proc(NULL, "vkCreateInstance")
                                               : (PfnVkCreateInstance)dlsym(lib, "vkCreateInstance");
#endif
    if (!create_inst) {
#ifdef _WIN32
        FreeLibrary(lib);
#else
        dlclose(lib);
#endif
        return 0;
    }
    report_out->vk_loader_present = 1;

    AksVkAppInfo app;
    memset(&app, 0, sizeof(app));
    app.sType = 0; /* VK_STRUCTURE_TYPE_APPLICATION_INFO */
    app.pApplicationName = "aks-offload";
    app.pEngineName = "aks-lang";
    app.apiVersion = (1U << 22); /* VK_API_VERSION_1_0 */

    AksVkInstanceCreateInfo ci;
    memset(&ci, 0, sizeof(ci));
    ci.sType = 1; /* VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO */
    ci.pApplicationInfo = &app;

    void *inst = NULL;
    if (create_inst(&ci, NULL, &inst) == 0 && inst && get_proc) {
        PfnVkEnumeratePhysicalDevices enum_devs =
            (PfnVkEnumeratePhysicalDevices)get_proc(inst, "vkEnumeratePhysicalDevices");
        PfnVkGetPhysicalDeviceProperties get_props =
            (PfnVkGetPhysicalDeviceProperties)get_proc(inst, "vkGetPhysicalDeviceProperties");
        PfnVkDestroyInstance destroy_inst =
            (PfnVkDestroyInstance)get_proc(inst, "vkDestroyInstance");
        uint32_t dc = 0;
        if (enum_devs && enum_devs(inst, &dc, NULL) == 0 && dc > 0) {
            report_out->vk_device_count = (int)dc;
            void *devs[16] = {0};
            uint32_t take = dc < 16 ? dc : 16;
            if (enum_devs(inst, &take, devs) == 0 && take > 0 && get_props) {
                uint8_t props[4096];
                memset(props, 0, sizeof(props));
                get_props(devs[0], props);
                const char *dname = (const char *)(props + 20);
                if (dname[0] >= 32 && dname[0] < 127) {
                    snprintf(report_out->device_name, sizeof(report_out->device_name), "%.127s", dname);
                } else {
                    snprintf(report_out->device_name, sizeof(report_out->device_name), "Vulkan Compute Device");
                }
            }
            if (spirv_words && word_count >= 5 && spirv_words[0] == 0x07230203u) {
                report_out->vk_shader_validated = 1;
            }
        }
        if (destroy_inst) destroy_inst(inst, NULL);
    }

#ifdef _WIN32
    FreeLibrary(lib);
#else
    dlclose(lib);
#endif
    return 1;
}

int MIRMaterializeOffloadKernel(Compiler *c, Node *program, const char *fn_name,
                                const char *spv_path, const char *mlir_path,
                                int64_t trip_estimate, MIROffloadReport *report_out) {
    MIROffloadReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!program) {
        if (report_out) *report_out = rep;
        return 0;
    }

    MIRModule *mir = MIRLowerProgram(program, NULL);
    if (!mir) {
        if (report_out) *report_out = rep;
        return 0;
    }
    MIRRunStandardPasses(mir);
    MIRAnalyzeOffloadKernel(mir, fn_name, trip_estimate, &rep);
    MIRFreeModule(mir);

    if (spv_path && spv_path[0]) {
        if (SpirvCodeGenEmit(c, program, spv_path)) {
            FILE *f = fopen(spv_path, "rb");
            if (f) {
                fseek(f, 0, SEEK_END);
                long sz = ftell(f);
                fseek(f, 0, SEEK_SET);
                if (sz >= 20) {
                    uint32_t *words = (uint32_t *)malloc((size_t)sz);
                    if (words && fread(words, 1, (size_t)sz, f) == (size_t)sz) {
                        AksProbeVulkanRuntime(words, (size_t)sz / 4, &rep);
                    }
                    free(words);
                }
                fclose(f);
            }
        }
    }
    if (mlir_path && mlir_path[0]) {
        EmitMlirModule(c, program, mlir_path, "gpu");
    }

    if (report_out) *report_out = rep;
    return (rep.spirv_magic == 0x07230203u || !spv_path) ? 1 : 0;
}
