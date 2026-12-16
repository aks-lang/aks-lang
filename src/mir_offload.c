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
#include <pthread.h>
static pthread_mutex_t g_vk_lib_mu = PTHREAD_MUTEX_INITIALIZER;
static void *g_vk_lib_cached = NULL;
static int g_vk_sess_init = 0;
static int g_vk_sess_ok = 0;
static void *g_vk_cached_inst = NULL;
static void *g_vk_cached_phys = NULL;
static void *(*g_vk_cached_get_proc)(void *, const char *) = NULL;
static int g_vk_cached_dev_count = 0;
static char g_vk_cached_dev_name[128] = {0};

static void *AksVkGetCachedLibPOSIXLocked(void) {
    if (!g_vk_lib_cached) {
        int flags = RTLD_LAZY;
#ifdef RTLD_NODELETE
        flags |= RTLD_NODELETE;
#endif
        g_vk_lib_cached = dlopen("libvulkan.so.1", flags);
        if (!g_vk_lib_cached) g_vk_lib_cached = dlopen("libMoltenVK.dylib", flags);
    }
    return g_vk_lib_cached;
}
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
            case MIR_CALL:
            case MIR_CALL_INDIRECT:
            case MIR_STRUCT_INIT:
            case MIR_ARRAY_INIT:
            case MIR_CLOSURE:
            case MIR_CONST_STR:
            default:
                rep.pure_kernel = 0;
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
typedef void *(*PfnVkGetDeviceProcAddr)(void *device, const char *pName);
typedef int (*PfnVkCreateInstance)(const void *pCreateInfo, const void *pAllocator, void **pInstance);
typedef void (*PfnVkDestroyInstance)(void *instance, const void *pAllocator);
typedef int (*PfnVkEnumeratePhysicalDevices)(void *instance, uint32_t *pCount, void **pDevices);
typedef void (*PfnVkGetPhysicalDeviceProperties)(void *physDev, void *pProperties);
typedef void (*PfnVkGetPhysicalDeviceQueueFamilyProperties)(void *physDev, uint32_t *pCount, void *pProps);
typedef void (*PfnVkGetPhysicalDeviceMemoryProperties)(void *physDev, void *pMemProps);
typedef int (*PfnVkCreateDevice)(void *physDev, const void *pCreateInfo, const void *pAlloc, void **pDevice);
typedef void (*PfnVkDestroyDevice)(void *device, const void *pAlloc);
typedef void (*PfnVkGetDeviceQueue)(void *device, uint32_t qFamIdx, uint32_t qIdx, void **pQueue);
typedef int (*PfnVkCreateShaderModule)(void *device, const void *pCreateInfo, const void *pAlloc, uint64_t *pModule);
typedef void (*PfnVkDestroyShaderModule)(void *device, uint64_t mod, const void *pAlloc);
typedef int (*PfnVkCreateBuffer)(void *device, const void *pCreateInfo, const void *pAlloc, uint64_t *pBuffer);
typedef void (*PfnVkDestroyBuffer)(void *device, uint64_t buf, const void *pAlloc);
typedef void (*PfnVkGetBufferMemoryRequirements)(void *device, uint64_t buf, void *pReqs);
typedef int (*PfnVkAllocateMemory)(void *device, const void *pAllocInfo, const void *pAlloc, uint64_t *pMem);
typedef void (*PfnVkFreeMemory)(void *device, uint64_t mem, const void *pAlloc);
typedef int (*PfnVkBindBufferMemory)(void *device, uint64_t buf, uint64_t mem, uint64_t offset);
typedef int (*PfnVkMapMemory)(void *device, uint64_t mem, uint64_t offset, uint64_t size, uint32_t flags, void **ppData);
typedef void (*PfnVkUnmapMemory)(void *device, uint64_t mem);
typedef int (*PfnVkCreateDescriptorSetLayout)(void *device, const void *pCI, const void *pAlloc, uint64_t *pLayout);
typedef void (*PfnVkDestroyDescriptorSetLayout)(void *device, uint64_t layout, const void *pAlloc);
typedef int (*PfnVkCreatePipelineLayout)(void *device, const void *pCI, const void *pAlloc, uint64_t *pLayout);
typedef void (*PfnVkDestroyPipelineLayout)(void *device, uint64_t layout, const void *pAlloc);
typedef int (*PfnVkCreateComputePipelines)(void *device, uint64_t cache, uint32_t cnt, const void *pCIs, const void *pAlloc, uint64_t *pPipes);
typedef void (*PfnVkDestroyPipeline)(void *device, uint64_t pipe, const void *pAlloc);
typedef int (*PfnVkCreateDescriptorPool)(void *device, const void *pCI, const void *pAlloc, uint64_t *pPool);
typedef void (*PfnVkDestroyDescriptorPool)(void *device, uint64_t pool, const void *pAlloc);
typedef int (*PfnVkAllocateDescriptorSets)(void *device, const void *pAI, uint64_t *pSets);
typedef void (*PfnVkUpdateDescriptorSets)(void *device, uint32_t writeCnt, const void *pWrites, uint32_t copyCnt, const void *pCopies);
typedef int (*PfnVkCreateCommandPool)(void *device, const void *pCI, const void *pAlloc, uint64_t *pPool);
typedef void (*PfnVkDestroyCommandPool)(void *device, uint64_t pool, const void *pAlloc);
typedef int (*PfnVkAllocateCommandBuffers)(void *device, const void *pAI, void **pCmdBufs);
typedef int (*PfnVkBeginCommandBuffer)(void *cmdBuf, const void *pBI);
typedef int (*PfnVkEndCommandBuffer)(void *cmdBuf);
typedef void (*PfnVkCmdBindPipeline)(void *cmdBuf, int bindPoint, uint64_t pipe);
typedef void (*PfnVkCmdBindDescriptorSets)(void *cmdBuf, int bindPoint, uint64_t layout, uint32_t firstSet, uint32_t setCnt, const uint64_t *pSets, uint32_t dynOffCnt, const uint32_t *pDynOffs);
typedef void (*PfnVkCmdDispatch)(void *cmdBuf, uint32_t gx, uint32_t gy, uint32_t gz);
typedef int (*PfnVkQueueSubmit)(void *queue, uint32_t submitCnt, const void *pSubmits, uint64_t fence);
typedef int (*PfnVkQueueWaitIdle)(void *queue);

typedef struct {
    int sType; const void *pNext; const char *pApplicationName;
    uint32_t applicationVersion; const char *pEngineName; uint32_t engineVersion; uint32_t apiVersion;
} AksVkAppInfo;

typedef struct {
    int sType; const void *pNext; uint32_t flags; const AksVkAppInfo *pApplicationInfo;
    uint32_t enabledLayerCount; const char *const *ppEnabledLayerNames;
    uint32_t enabledExtensionCount; const char *const *ppEnabledExtensionNames;
} AksVkInstanceCreateInfo;

typedef struct {
    int sType; const void *pNext; uint32_t flags; uint32_t queueFamilyIndex;
    uint32_t queueCount; const float *pQueuePriorities;
} AksVkDeviceQueueCreateInfo;

typedef struct {
    int sType; const void *pNext; uint32_t flags; uint32_t queueCreateInfoCount;
    const AksVkDeviceQueueCreateInfo *pQueueCreateInfos;
    uint32_t enabledLayerCount; const char *const *ppEnabledLayerNames;
    uint32_t enabledExtensionCount; const char *const *ppEnabledExtensionNames;
    const void *pEnabledFeatures;
} AksVkDeviceCreateInfo;

typedef struct { int sType; const void *pNext; uint32_t flags; size_t codeSize; const uint32_t *pCode; } AksVkShaderModuleCreateInfo;
typedef struct { int sType; const void *pNext; uint32_t flags; uint64_t size; uint32_t usage; int sharingMode; uint32_t qfCount; const uint32_t *pQFs; } AksVkBufferCreateInfo;
typedef struct { uint64_t size; uint64_t alignment; uint32_t memoryTypeBits; uint32_t pad; } AksVkMemReqs;
typedef struct { int sType; const void *pNext; uint64_t allocationSize; uint32_t memoryTypeIndex; } AksVkMemAllocInfo;
typedef struct { uint32_t flags; uint32_t heapIndex; } AksVkMemType;
typedef struct { uint64_t size; uint32_t flags; } AksVkMemHeap;
typedef struct { uint32_t typeCount; AksVkMemType types[32]; uint32_t heapCount; AksVkMemHeap heaps[16]; } AksVkPhysMemProps;
typedef struct { uint32_t binding; int descriptorType; uint32_t descriptorCount; uint32_t stageFlags; const uint64_t *pImmutableSamplers; } AksVkDescBinding;
typedef struct { int sType; const void *pNext; uint32_t flags; uint32_t bindingCount; const AksVkDescBinding *pBindings; } AksVkDescLayoutCI;
typedef struct { int sType; const void *pNext; uint32_t flags; uint32_t setLayoutCount; const uint64_t *pSetLayouts; uint32_t pushCount; const void *pPush; } AksVkPipelineLayoutCI;
typedef struct { int sType; const void *pNext; uint32_t flags; uint32_t stage; uint64_t module; const char *pName; const void *pSpec; } AksVkShaderStageCI;
typedef struct { int sType; const void *pNext; uint32_t flags; AksVkShaderStageCI stage; uint64_t layout; uint64_t basePipe; int32_t baseIdx; } AksVkComputePipeCI;
typedef struct { int type; uint32_t descriptorCount; } AksVkDescPoolSize;
typedef struct { int sType; const void *pNext; uint32_t flags; uint32_t maxSets; uint32_t poolSizeCount; const AksVkDescPoolSize *pPoolSizes; } AksVkDescPoolCI;
typedef struct { int sType; const void *pNext; uint64_t pool; uint32_t setCount; const uint64_t *pSetLayouts; } AksVkDescSetAI;
typedef struct { uint64_t buffer; uint64_t offset; uint64_t range; } AksVkDescBufInfo;
typedef struct { int sType; const void *pNext; uint64_t dstSet; uint32_t dstBinding; uint32_t dstElem; uint32_t count; int type; const void *pImg; const AksVkDescBufInfo *pBuf; const uint64_t *pTexel; } AksVkWriteDescSet;
typedef struct { int sType; const void *pNext; uint32_t flags; uint32_t queueFamilyIndex; } AksVkCmdPoolCI;
typedef struct { int sType; const void *pNext; uint64_t pool; int level; uint32_t count; } AksVkCmdBufAI;
typedef struct { int sType; const void *pNext; uint32_t flags; const void *pInh; } AksVkCmdBufBI;
typedef struct { int sType; const void *pNext; uint32_t waitCnt; const uint64_t *pWait; const uint32_t *pStages; uint32_t cmdCnt; void *const *pCmds; uint32_t sigCnt; const uint64_t *pSig; } AksVkSubmitInfo;

typedef struct {
#ifdef _WIN32
    HMODULE lib;
#else
    void *lib;
#endif
    PfnVkGetInstanceProcAddr get_proc;
    PfnVkDestroyInstance destroy_inst;
    void *inst;
    void *phys_dev;
} AksVkSession;

static int AksVkOpenSessionUncached(AksVkSession *sess, MIROffloadReport *rep) {
    memset(sess, 0, sizeof(*sess));
#ifdef _WIN32
    sess->lib = LoadLibraryA("vulkan-1.dll");
    if (!sess->lib) return 0;
    { FARPROC fp = GetProcAddress(sess->lib, "vkGetInstanceProcAddr"); memcpy(&sess->get_proc, &fp, sizeof(sess->get_proc)); }
    PfnVkCreateInstance create_inst = NULL;
    if (sess->get_proc) create_inst = (PfnVkCreateInstance)sess->get_proc(NULL, "vkCreateInstance");
    else { FARPROC fp = GetProcAddress(sess->lib, "vkCreateInstance"); memcpy(&create_inst, &fp, sizeof(create_inst)); }
#else
    sess->lib = AksVkGetCachedLibPOSIXLocked();
    if (!sess->lib) return 0;
    sess->get_proc = (PfnVkGetInstanceProcAddr)dlsym(sess->lib, "vkGetInstanceProcAddr");
    PfnVkCreateInstance create_inst = sess->get_proc ? (PfnVkCreateInstance)sess->get_proc(NULL, "vkCreateInstance")
                                                     : (PfnVkCreateInstance)dlsym(sess->lib, "vkCreateInstance");
#endif
    if (!create_inst) {
#ifdef _WIN32
        FreeLibrary(sess->lib);
#endif
        sess->lib = NULL;
        return 0;
    }
    if (rep) rep->vk_loader_present = 1;

    AksVkAppInfo app = { 0, NULL, "aks-offload", 1, "aks-lang", 1, (1U << 22) };
    AksVkInstanceCreateInfo ci = { 1, NULL, 0, &app, 0, NULL, 0, NULL };
    if (create_inst(&ci, NULL, &sess->inst) != 0 || !sess->inst || !sess->get_proc) {
#ifdef _WIN32
        FreeLibrary(sess->lib);
#endif
        sess->lib = NULL;
        return 0;
    }
    sess->destroy_inst = (PfnVkDestroyInstance)sess->get_proc(sess->inst, "vkDestroyInstance");
    PfnVkEnumeratePhysicalDevices enum_devs = (PfnVkEnumeratePhysicalDevices)sess->get_proc(sess->inst, "vkEnumeratePhysicalDevices");
    PfnVkGetPhysicalDeviceProperties get_props = (PfnVkGetPhysicalDeviceProperties)sess->get_proc(sess->inst, "vkGetPhysicalDeviceProperties");
    uint32_t dc = 0;
    if (enum_devs && enum_devs(sess->inst, &dc, NULL) == 0 && dc > 0) {
        if (rep) rep->vk_device_count = (int)dc;
        void *devs[16] = {0};
        uint32_t take = dc < 16 ? dc : 16;
        if (enum_devs(sess->inst, &take, devs) == 0 && take > 0) {
            int chosen = 0;
            if (get_props) {
                for (uint32_t i = 0; i < take; i++) {
                    uint8_t props[4096];
                    memset(props, 0, sizeof(props));
                    get_props(devs[i], props);
                    uint32_t dtype = 0;
                    memcpy(&dtype, props + 16, sizeof(dtype));
                    if (dtype == 2 /* DISCRETE_GPU */) { chosen = (int)i; break; }
                }
                uint8_t props[4096];
                memset(props, 0, sizeof(props));
                get_props(devs[chosen], props);
                const char *dname = (const char *)(props + 20);
                if (rep) {
                    if (dname[0] >= 32 && dname[0] < 127) snprintf(rep->device_name, sizeof(rep->device_name), "%.127s", dname);
                    else snprintf(rep->device_name, sizeof(rep->device_name), "Vulkan Compute Device");
                }
            }
            sess->phys_dev = devs[chosen];
        }
    }
    return 1;
}

#ifndef _WIN32
static int AksVkOpenSession(AksVkSession *sess, MIROffloadReport *rep) {
    memset(sess, 0, sizeof(*sess));
    pthread_mutex_lock(&g_vk_lib_mu);
    if (!g_vk_sess_init) {
        MIROffloadReport tmp = {0};
        AksVkSession s = {0};
        g_vk_sess_ok = AksVkOpenSessionUncached(&s, &tmp);
        if (g_vk_sess_ok) {
            g_vk_cached_inst = s.inst;
            g_vk_cached_phys = s.phys_dev;
            g_vk_cached_get_proc = s.get_proc;
            g_vk_cached_dev_count = tmp.vk_device_count;
            snprintf(g_vk_cached_dev_name, sizeof(g_vk_cached_dev_name), "%.127s", tmp.device_name);
        }
        g_vk_sess_init = 1;
    }
    int ok = g_vk_sess_ok;
    if (ok) {
        sess->lib = g_vk_lib_cached;
        sess->inst = g_vk_cached_inst;
        sess->phys_dev = g_vk_cached_phys;
        sess->get_proc = g_vk_cached_get_proc;
        if (rep) {
            rep->vk_loader_present = 1;
            rep->vk_device_count = g_vk_cached_dev_count;
            snprintf(rep->device_name, sizeof(rep->device_name), "%.127s", g_vk_cached_dev_name);
        }
    }
    pthread_mutex_unlock(&g_vk_lib_mu);
    return ok;
}
#else
static int AksVkOpenSession(AksVkSession *sess, MIROffloadReport *rep) {
    return AksVkOpenSessionUncached(sess, rep);
}
#endif

static void AksVkCloseSession(AksVkSession *sess) {
#ifdef _WIN32
    if (sess->inst && sess->destroy_inst) sess->destroy_inst(sess->inst, NULL);
    if (sess->lib) FreeLibrary(sess->lib);
#endif
    memset(sess, 0, sizeof(*sess));
}

static uint32_t AksVkFindComputeQueueFamily(AksVkSession *sess) {
    PfnVkGetPhysicalDeviceQueueFamilyProperties get_qf =
        (PfnVkGetPhysicalDeviceQueueFamilyProperties)sess->get_proc(sess->inst, "vkGetPhysicalDeviceQueueFamilyProperties");
    if (!get_qf || !sess->phys_dev) return 0;
    uint32_t cnt = 0;
    get_qf(sess->phys_dev, &cnt, NULL);
    if (cnt == 0) return 0;
    if (cnt > 16) cnt = 16;
    uint32_t raw_props[16 * 6]; /* VkQueueFamilyProperties is 24 bytes (6 uint32s) */
    memset(raw_props, 0, sizeof(raw_props));
    get_qf(sess->phys_dev, &cnt, raw_props);
    for (uint32_t i = 0; i < cnt; i++) {
        if (raw_props[i * 6] & 0x2u /* VK_QUEUE_COMPUTE_BIT */) return i;
    }
    return 0;
}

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
    AksVkSession sess;
    if (!AksVkOpenSession(&sess, report_out)) return 0;
    if (sess.phys_dev && spirv_words && word_count >= 5 && spirv_words[0] == 0x07230203u) {
        report_out->vk_shader_validated = 1;
    }
    AksVkCloseSession(&sess);
    return 1;
}

int AksVulkanDispatchI32(const uint32_t *spirv_words, size_t word_count,
                         int32_t *host_buf, size_t elem_count,
                         uint32_t groups_x, MIROffloadReport *report_out) {
    MIROffloadReport local;
    memset(&local, 0, sizeof(local));
    if (!spirv_words || word_count < 5 || !host_buf || elem_count == 0) {
        if (report_out) *report_out = local;
        return 0;
    }
    local.spirv_magic = spirv_words[0];
    local.spirv_bytes = word_count * 4;

    AksVkSession sess;
    if (!AksVkOpenSession(&sess, &local) || !sess.phys_dev) {
        AksVkCloseSession(&sess);
        if (report_out) *report_out = local;
        return 0;
    }

    uint32_t qfam = AksVkFindComputeQueueFamily(&sess);
    float qprio = 1.0f;
    AksVkDeviceQueueCreateInfo qci = { 2, NULL, 0, qfam, 1, &qprio };
    AksVkDeviceCreateInfo dci = { 3, NULL, 0, 1, &qci, 0, NULL, 0, NULL, NULL };

    PfnVkCreateDevice create_dev = (PfnVkCreateDevice)sess.get_proc(sess.inst, "vkCreateDevice");
    PfnVkGetDeviceProcAddr get_dev_proc = (PfnVkGetDeviceProcAddr)sess.get_proc(sess.inst, "vkGetDeviceProcAddr");
    PfnVkGetPhysicalDeviceMemoryProperties get_mem_props =
        (PfnVkGetPhysicalDeviceMemoryProperties)sess.get_proc(sess.inst, "vkGetPhysicalDeviceMemoryProperties");
    void *dev = NULL;
    if (!create_dev || !get_dev_proc || !get_mem_props ||
        create_dev(sess.phys_dev, &dci, NULL, &dev) != 0 || !dev) {
        AksVkCloseSession(&sess);
        if (report_out) *report_out = local;
        return 0;
    }

    PfnVkDestroyDevice destroy_dev = (PfnVkDestroyDevice)get_dev_proc(dev, "vkDestroyDevice");
    PfnVkGetDeviceQueue get_queue = (PfnVkGetDeviceQueue)get_dev_proc(dev, "vkGetDeviceQueue");
    PfnVkCreateShaderModule create_sm = (PfnVkCreateShaderModule)get_dev_proc(dev, "vkCreateShaderModule");
    PfnVkDestroyShaderModule destroy_sm = (PfnVkDestroyShaderModule)get_dev_proc(dev, "vkDestroyShaderModule");
    PfnVkCreateBuffer create_buf = (PfnVkCreateBuffer)get_dev_proc(dev, "vkCreateBuffer");
    PfnVkDestroyBuffer destroy_buf = (PfnVkDestroyBuffer)get_dev_proc(dev, "vkDestroyBuffer");
    PfnVkGetBufferMemoryRequirements get_breqs = (PfnVkGetBufferMemoryRequirements)get_dev_proc(dev, "vkGetBufferMemoryRequirements");
    PfnVkAllocateMemory alloc_mem = (PfnVkAllocateMemory)get_dev_proc(dev, "vkAllocateMemory");
    PfnVkFreeMemory free_mem = (PfnVkFreeMemory)get_dev_proc(dev, "vkFreeMemory");
    PfnVkBindBufferMemory bind_buf = (PfnVkBindBufferMemory)get_dev_proc(dev, "vkBindBufferMemory");
    PfnVkMapMemory map_mem = (PfnVkMapMemory)get_dev_proc(dev, "vkMapMemory");
    PfnVkUnmapMemory unmap_mem = (PfnVkUnmapMemory)get_dev_proc(dev, "vkUnmapMemory");
    PfnVkCreateDescriptorSetLayout create_dl = (PfnVkCreateDescriptorSetLayout)get_dev_proc(dev, "vkCreateDescriptorSetLayout");
    PfnVkDestroyDescriptorSetLayout destroy_dl = (PfnVkDestroyDescriptorSetLayout)get_dev_proc(dev, "vkDestroyDescriptorSetLayout");
    PfnVkCreatePipelineLayout create_pl = (PfnVkCreatePipelineLayout)get_dev_proc(dev, "vkCreatePipelineLayout");
    PfnVkDestroyPipelineLayout destroy_pl = (PfnVkDestroyPipelineLayout)get_dev_proc(dev, "vkDestroyPipelineLayout");
    PfnVkCreateComputePipelines create_cp = (PfnVkCreateComputePipelines)get_dev_proc(dev, "vkCreateComputePipelines");
    PfnVkDestroyPipeline destroy_p = (PfnVkDestroyPipeline)get_dev_proc(dev, "vkDestroyPipeline");
    PfnVkCreateDescriptorPool create_dp = (PfnVkCreateDescriptorPool)get_dev_proc(dev, "vkCreateDescriptorPool");
    PfnVkDestroyDescriptorPool destroy_dp = (PfnVkDestroyDescriptorPool)get_dev_proc(dev, "vkDestroyDescriptorPool");
    PfnVkAllocateDescriptorSets alloc_ds = (PfnVkAllocateDescriptorSets)get_dev_proc(dev, "vkAllocateDescriptorSets");
    PfnVkUpdateDescriptorSets update_ds = (PfnVkUpdateDescriptorSets)get_dev_proc(dev, "vkUpdateDescriptorSets");
    PfnVkCreateCommandPool create_cmdp = (PfnVkCreateCommandPool)get_dev_proc(dev, "vkCreateCommandPool");
    PfnVkDestroyCommandPool destroy_cmdp = (PfnVkDestroyCommandPool)get_dev_proc(dev, "vkDestroyCommandPool");
    PfnVkAllocateCommandBuffers alloc_cb = (PfnVkAllocateCommandBuffers)get_dev_proc(dev, "vkAllocateCommandBuffers");
    PfnVkBeginCommandBuffer begin_cb = (PfnVkBeginCommandBuffer)get_dev_proc(dev, "vkBeginCommandBuffer");
    PfnVkEndCommandBuffer end_cb = (PfnVkEndCommandBuffer)get_dev_proc(dev, "vkEndCommandBuffer");
    PfnVkCmdBindPipeline bind_pipe = (PfnVkCmdBindPipeline)get_dev_proc(dev, "vkCmdBindPipeline");
    PfnVkCmdBindDescriptorSets bind_ds = (PfnVkCmdBindDescriptorSets)get_dev_proc(dev, "vkCmdBindDescriptorSets");
    PfnVkCmdDispatch cmd_dispatch = (PfnVkCmdDispatch)get_dev_proc(dev, "vkCmdDispatch");
    PfnVkQueueSubmit queue_submit = (PfnVkQueueSubmit)get_dev_proc(dev, "vkQueueSubmit");
    PfnVkQueueWaitIdle queue_idle = (PfnVkQueueWaitIdle)get_dev_proc(dev, "vkQueueWaitIdle");

    uint64_t mod = 0, buf = 0, mem = 0, dl = 0, pl = 0, pipe = 0, dp = 0, dset = 0, cmdp = 0;
    void *queue = NULL, *cmd = NULL;
    int executed = 0;
    size_t bytes = elem_count * sizeof(int32_t);
    if (!create_sm || !create_buf || !get_breqs || !alloc_mem || !bind_buf ||
        !map_mem || !unmap_mem || !create_dl || !create_pl || !create_cp ||
        !create_dp || !alloc_ds || !update_ds || !create_cmdp || !alloc_cb ||
        !begin_cb || !end_cb || !bind_pipe || !bind_ds || !cmd_dispatch ||
        !get_queue || !queue_submit || !queue_idle) goto cleanup;

    AksVkShaderModuleCreateInfo smci = { 16, NULL, 0, word_count * 4, spirv_words };
    if (!create_sm || create_sm(dev, &smci, NULL, &mod) != 0) goto cleanup;

    AksVkBufferCreateInfo bci = { 12, NULL, 0, (uint64_t)bytes, 0x20u /* STORAGE_BUFFER */, 0 /* EXCLUSIVE */, 0, NULL };
    if (!create_buf || create_buf(dev, &bci, NULL, &buf) != 0) goto cleanup;

    AksVkMemReqs reqs = {0};
    get_breqs(dev, buf, &reqs);
    AksVkPhysMemProps mprops;
    memset(&mprops, 0, sizeof(mprops));
    get_mem_props(sess.phys_dev, &mprops);
    uint32_t mtype = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < mprops.typeCount && i < 32; i++) {
        if ((reqs.memoryTypeBits & (1u << i)) && ((mprops.types[i].flags & 0x6u) == 0x6u)) {
            mtype = i;
            break;
        }
    }
    if (mtype == 0xFFFFFFFFu) goto cleanup;

    AksVkMemAllocInfo mai = { 5, NULL, reqs.size, mtype };
    if (alloc_mem(dev, &mai, NULL, &mem) != 0 || bind_buf(dev, buf, mem, 0) != 0) goto cleanup;

    void *mapped = NULL;
    if (map_mem(dev, mem, 0, bytes, 0, &mapped) != 0 || !mapped) goto cleanup;
    memcpy(mapped, host_buf, bytes);
    unmap_mem(dev, mem);

    AksVkDescBinding bind0 = { 0, 7 /* STORAGE_BUFFER */, 1, 0x20u /* COMPUTE_BIT */, NULL };
    AksVkDescLayoutCI dlci = { 32, NULL, 0, 1, &bind0 };
    if (create_dl(dev, &dlci, NULL, &dl) != 0) goto cleanup;

    AksVkPipelineLayoutCI plci = { 30, NULL, 0, 1, &dl, 0, NULL };
    if (create_pl(dev, &plci, NULL, &pl) != 0) goto cleanup;

    AksVkComputePipeCI cpci = { 29, NULL, 0, { 18, NULL, 0, 0x20u, mod, "main", NULL }, pl, 0, -1 };
    if (create_cp(dev, 0, 1, &cpci, NULL, &pipe) != 0) goto cleanup;
    local.vk_shader_validated = 1;

    AksVkDescPoolSize psize = { 7, 1 };
    AksVkDescPoolCI dpci = { 33, NULL, 0, 1, 1, &psize };
    if (create_dp(dev, &dpci, NULL, &dp) != 0) goto cleanup;

    AksVkDescSetAI dsai = { 34, NULL, dp, 1, &dl };
    if (alloc_ds(dev, &dsai, &dset) != 0) goto cleanup;

    AksVkDescBufInfo dbi = { buf, 0, (uint64_t)bytes };
    AksVkWriteDescSet wds = { 35, NULL, dset, 0, 0, 1, 7, NULL, &dbi, NULL };
    update_ds(dev, 1, &wds, 0, NULL);

    AksVkCmdPoolCI cpci2 = { 39, NULL, 0, qfam };
    if (create_cmdp(dev, &cpci2, NULL, &cmdp) != 0) goto cleanup;

    AksVkCmdBufAI cbai = { 40, NULL, cmdp, 0, 1 };
    if (alloc_cb(dev, &cbai, &cmd) != 0) goto cleanup;

    AksVkCmdBufBI cbbi = { 42, NULL, 4u /* ONE_TIME_SUBMIT */, NULL };
    if (begin_cb(cmd, &cbbi) != 0) goto cleanup;
    bind_pipe(cmd, 1 /* COMPUTE */, pipe);
    bind_ds(cmd, 1 /* COMPUTE */, pl, 0, 1, &dset, 0, NULL);
    cmd_dispatch(cmd, groups_x > 0 ? groups_x : 1, 1, 1);
    if (end_cb(cmd) != 0) goto cleanup;

    get_queue(dev, qfam, 0, &queue);
    AksVkSubmitInfo si = { 4, NULL, 0, NULL, NULL, 1, &cmd, 0, NULL };
    if (queue && queue_submit(queue, 1, &si, 0) == 0 && queue_idle(queue) == 0) {
        void *out_ptr = NULL;
        if (map_mem(dev, mem, 0, bytes, 0, &out_ptr) == 0 && out_ptr) {
            memcpy(host_buf, out_ptr, bytes);
            unmap_mem(dev, mem);
            executed = 1;
            local.vk_compute_executed = 1;
        }
    }

cleanup:
    if (cmdp && destroy_cmdp) destroy_cmdp(dev, cmdp, NULL);
    if (dp && destroy_dp) destroy_dp(dev, dp, NULL);
    if (pipe && destroy_p) destroy_p(dev, pipe, NULL);
    if (pl && destroy_pl) destroy_pl(dev, pl, NULL);
    if (dl && destroy_dl) destroy_dl(dev, dl, NULL);
    if (buf && destroy_buf) destroy_buf(dev, buf, NULL);
    if (mem && free_mem) free_mem(dev, mem, NULL);
    if (mod && destroy_sm) destroy_sm(dev, mod, NULL);
    if (dev && destroy_dev) destroy_dev(dev, NULL);
    AksVkCloseSession(&sess);
    if (report_out) *report_out = local;
    return executed;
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
