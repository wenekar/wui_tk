/* Dynamic Vulkan 1.3 device loader, pipeline cache, and timeline retirement ring. */

#if !defined(_WIN32) && !defined(__APPLE__) && !defined(_GNU_SOURCE)
#  define _GNU_SOURCE
#endif

#include "render/gpu/vulkan/internal.h"
#include "render/gpu/vulkan/vulkan_shaders_spv.h"
#include "render/internal/gpu_atlas.h"
#include "render/internal/gpu_external.h"
#include "wui_tk/types.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__SANITIZE_ADDRESS__)
#  define WUI_TK_VK_ASAN_ACTIVE 1
#elif defined(__has_feature)
#  if __has_feature(address_sanitizer)
#    define WUI_TK_VK_ASAN_ACTIVE 1
#  endif
#endif

#if defined(__GLIBC__) && !defined(WUI_TK_VK_ASAN_ACTIVE)
#include <malloc.h>
#endif

#ifdef _WIN32
#include <windows.h>
/* Win32 aliases this name, which the Vulkan function table also uses. */
#undef CreateSemaphore
#else
#include <dlfcn.h>
#endif

static void *vk_dlopen(const char **out_soname) {
    if (out_soname) {
        *out_soname = NULL;
    }
#ifdef _WIN32
    /* The default search also covers the current directory, which can hold a planted DLL. YASL
     * looks for the loader in the same place. */
    return (void *)LoadLibraryExW(L"vulkan-1.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
#else
    int flags = RTLD_LAZY | RTLD_LOCAL;
#if defined(WUI_TK_VK_ASAN_ACTIVE) && defined(RTLD_NODELETE)
    /* Keep the Vulkan loader mapped under ASan/LSan so leak reports symbolize stacks. */
    flags |= RTLD_NODELETE;
#endif
#if defined(__APPLE__)
    static const char *const names[] = {
        "libvulkan.1.dylib",
        "libMoltenVK.dylib",
    };
#else
    static const char *const names[] = {
        "libvulkan.so.1",
        "libvulkan.so",
    };
#endif
    for (size_t i = 0u; i < sizeof(names) / sizeof(names[0]); i++) {
        void *lib = dlopen(names[i], flags);
        if (lib) {
            if (out_soname) {
                *out_soname = names[i];
            }
            return lib;
        }
    }
    return NULL;
#endif
}

/* Pins the loaded Vulkan loader once a real VkDevice exists so ICDs that register
 * atexit handlers cannot crash on a later dlclose(). Failed init skips this so
 * CPU fallback unmaps libvulkan cleanly. */
static void vk_pin_loaded(const char *soname) {
#if !defined(_WIN32) && defined(RTLD_NOLOAD) && defined(RTLD_NODELETE)
    if (!soname) {
        return;
    }
    void *pinned = dlopen(soname, RTLD_LAZY | RTLD_LOCAL | RTLD_NOLOAD | RTLD_NODELETE);
    if (pinned) {
        dlclose(pinned);
    }
#else
    (void)soname;
#endif
}

static void vk_dlclose(void *lib) {
    if (!lib) {
        return;
    }
#ifdef _WIN32
    FreeLibrary((HMODULE)lib);
#else
    dlclose(lib);
#endif
}

static void *vk_dlsym(void *lib, const char *name) {
#ifdef _WIN32
    return (void *)(uintptr_t)GetProcAddress((HMODULE)lib, name);
#else
    return dlsym(lib, name);
#endif
}

typedef struct vk_sym_desc {
    size_t offset;
    const char *name;
    bool optional;
} vk_sym_desc;

#define VK_SYM_REQ(field) { offsetof(wui_tk_vk_fns, field), "vk" #field, false }
#define VK_SYM_OPT(field) { offsetof(wui_tk_vk_fns, field), "vk" #field, true }

static bool resolve_instance_syms(wui_tk_gpu_context *ctx, VkInstance instance,
                                  const vk_sym_desc *syms, size_t count) {
    char *base = (char *)&ctx->vk;
    for (size_t i = 0; i < count; i++) {
        PFN_vkVoidFunction fn = ctx->get_instance_proc_addr(instance, syms[i].name);
        if (!fn && !syms[i].optional) {
            return false;
        }
        memcpy(base + syms[i].offset, &fn, sizeof(fn));
    }
    return true;
}

static bool resolve_device_syms(wui_tk_gpu_context *ctx,
                                const vk_sym_desc *syms, size_t count) {
    char *base = (char *)&ctx->vk;
    for (size_t i = 0; i < count; i++) {
        PFN_vkVoidFunction fn = ctx->vk.GetDeviceProcAddr(ctx->device, syms[i].name);
        if (!fn && !syms[i].optional) {
            return false;
        }
        memcpy(base + syms[i].offset, &fn, sizeof(fn));
    }
    return true;
}

static bool load_global_fns(wui_tk_gpu_context *ctx) {
    static const vk_sym_desc syms[] = {
        VK_SYM_REQ(EnumerateInstanceExtensionProperties),
        VK_SYM_OPT(EnumerateInstanceLayerProperties),
        VK_SYM_REQ(CreateInstance),
    };
    return resolve_instance_syms(ctx, VK_NULL_HANDLE, syms, sizeof(syms) / sizeof(syms[0]));
}

static bool load_instance_fns(wui_tk_gpu_context *ctx) {
    static const vk_sym_desc syms[] = {
        VK_SYM_REQ(DestroyInstance),
        VK_SYM_REQ(EnumeratePhysicalDevices),
        VK_SYM_REQ(GetPhysicalDeviceProperties),
        VK_SYM_REQ(GetPhysicalDeviceFeatures2),
        VK_SYM_REQ(EnumerateDeviceExtensionProperties),
        VK_SYM_REQ(GetPhysicalDeviceQueueFamilyProperties),
        VK_SYM_REQ(GetPhysicalDeviceMemoryProperties),
        VK_SYM_REQ(CreateDevice),
        VK_SYM_REQ(GetDeviceProcAddr),
        VK_SYM_OPT(GetPhysicalDeviceSurfaceSupportKHR),
        VK_SYM_OPT(GetPhysicalDeviceSurfacePresentModesKHR),
        VK_SYM_OPT(GetPhysicalDeviceSurfaceFormatsKHR),
        VK_SYM_OPT(GetPhysicalDeviceSurfaceCapabilitiesKHR),
        VK_SYM_OPT(GetPhysicalDeviceSurfaceCapabilities2KHR),
        VK_SYM_OPT(GetPhysicalDeviceCalibrateableTimeDomainsKHR),
        VK_SYM_OPT(DestroySurfaceKHR),
    };
    return resolve_instance_syms(ctx, ctx->instance, syms, sizeof(syms) / sizeof(syms[0]));
}

static bool load_device_fns(wui_tk_gpu_context *ctx) {
    static const vk_sym_desc syms[] = {
        VK_SYM_REQ(DestroyDevice),
        VK_SYM_REQ(GetDeviceQueue),
        VK_SYM_REQ(DeviceWaitIdle),
        VK_SYM_REQ(QueueWaitIdle),
        VK_SYM_REQ(QueueSubmit2),
        VK_SYM_REQ(AllocateMemory),
        VK_SYM_REQ(FreeMemory),
        VK_SYM_REQ(MapMemory),
        VK_SYM_REQ(UnmapMemory),
        VK_SYM_REQ(InvalidateMappedMemoryRanges),
        VK_SYM_REQ(CreateBuffer),
        VK_SYM_REQ(DestroyBuffer),
        VK_SYM_REQ(GetBufferMemoryRequirements),
        VK_SYM_REQ(BindBufferMemory),
        VK_SYM_REQ(CreateImage),
        VK_SYM_REQ(DestroyImage),
        VK_SYM_REQ(GetImageMemoryRequirements),
        VK_SYM_REQ(BindImageMemory),
        VK_SYM_REQ(CreateImageView),
        VK_SYM_REQ(DestroyImageView),
        VK_SYM_REQ(CreateDescriptorPool),
        VK_SYM_REQ(DestroyDescriptorPool),
        VK_SYM_REQ(CreateDescriptorSetLayout),
        VK_SYM_REQ(DestroyDescriptorSetLayout),
        VK_SYM_REQ(AllocateDescriptorSets),
        VK_SYM_REQ(FreeDescriptorSets),
        VK_SYM_REQ(UpdateDescriptorSets),
        VK_SYM_REQ(CreatePipelineLayout),
        VK_SYM_REQ(DestroyPipelineLayout),
        VK_SYM_REQ(CreateSampler),
        VK_SYM_REQ(DestroySampler),
        VK_SYM_REQ(CreatePipelineCache),
        VK_SYM_REQ(DestroyPipelineCache),
        VK_SYM_REQ(CreateShaderModule),
        VK_SYM_REQ(DestroyShaderModule),
        VK_SYM_REQ(CreateGraphicsPipelines),
        VK_SYM_REQ(DestroyPipeline),
        VK_SYM_REQ(CreateCommandPool),
        VK_SYM_REQ(DestroyCommandPool),
        VK_SYM_REQ(ResetCommandPool),
        VK_SYM_REQ(AllocateCommandBuffers),
        VK_SYM_REQ(BeginCommandBuffer),
        VK_SYM_REQ(EndCommandBuffer),
        VK_SYM_REQ(CmdPipelineBarrier2),
        VK_SYM_REQ(CmdClearColorImage),
        VK_SYM_REQ(CmdClearAttachments),
        VK_SYM_REQ(CmdCopyBufferToImage),
        VK_SYM_REQ(CmdCopyImageToBuffer),
        VK_SYM_REQ(CmdBeginRendering),
        VK_SYM_REQ(CmdEndRendering),
        VK_SYM_REQ(CmdSetViewport),
        VK_SYM_REQ(CmdSetScissor),
        VK_SYM_REQ(CmdPushConstants),
        VK_SYM_REQ(CmdBindDescriptorSets),
        VK_SYM_REQ(CmdBindVertexBuffers),
        VK_SYM_REQ(CmdBindPipeline),
        VK_SYM_REQ(CmdDraw),
        VK_SYM_REQ(CreateSemaphore),
        VK_SYM_REQ(DestroySemaphore),
        VK_SYM_REQ(GetSemaphoreCounterValue),
        VK_SYM_REQ(WaitSemaphores),
        VK_SYM_OPT(CreateFence),
        VK_SYM_OPT(DestroyFence),
        VK_SYM_OPT(ResetFences),
        VK_SYM_OPT(GetFenceStatus),
        VK_SYM_OPT(WaitForFences),
        VK_SYM_OPT(CreateSwapchainKHR),
        VK_SYM_OPT(DestroySwapchainKHR),
        VK_SYM_OPT(GetSwapchainImagesKHR),
        VK_SYM_OPT(AcquireNextImageKHR),
        VK_SYM_OPT(QueuePresentKHR),
        VK_SYM_OPT(ReleaseSwapchainImagesKHR),
        VK_SYM_OPT(GetCalibratedTimestampsKHR),
        VK_SYM_OPT(WaitForPresent2KHR),
        VK_SYM_OPT(SetSwapchainPresentTimingQueueSizeEXT),
        VK_SYM_OPT(GetSwapchainTimingPropertiesEXT),
        VK_SYM_OPT(GetSwapchainTimeDomainPropertiesEXT),
        VK_SYM_OPT(GetPastPresentationTimingEXT),
    };
    return resolve_device_syms(ctx, syms, sizeof(syms) / sizeof(syms[0]));
}

static bool find_extension(const VkExtensionProperties *list, uint32_t count,
                           const char *name, uint32_t *out_spec_version) {
    for (uint32_t i = 0; i < count; i++) {
        if (strcmp(list[i].extensionName, name) == 0) {
            if (out_spec_version) {
                *out_spec_version = list[i].specVersion;
            }
            return true;
        }
    }
    return false;
}

static bool has_extension(const VkExtensionProperties *list, uint32_t count, const char *name) {
    return find_extension(list, count, name, NULL);
}

static bool has_layer(const VkLayerProperties *list, uint32_t count, const char *name) {
    for (uint32_t i = 0; i < count; i++) {
        if (strcmp(list[i].layerName, name) == 0) {
            return true;
        }
    }
    return false;
}

static bool str_contains_ascii_ci(const char *haystack, wui_tk_str needle) {
    if (wui_tk_str_is_empty(needle)) {
        return true;
    }
    if (!haystack) {
        return false;
    }
    size_t hlen = strlen(haystack);
    if (needle.len > hlen) {
        return false;
    }
    for (size_t i = 0; i <= hlen - needle.len; i++) {
        bool match = true;
        for (size_t j = 0; j < needle.len; j++) {
            unsigned char ca = (unsigned char)haystack[i + j];
            unsigned char cb = (unsigned char)needle.data[j];
            if (tolower(ca) != tolower(cb)) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

static bool create_owned_instance(wui_tk_gpu_context *ctx, const wui_tk_gpu_desc *desc) {
    static const char *const surface_exts[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        "VK_KHR_wayland_surface",
        "VK_KHR_xlib_surface",
        "VK_KHR_xcb_surface",
        "VK_KHR_win32_surface",
        "VK_EXT_metal_surface",
    };

    uint32_t ext_count = 0;
    const char *enabled_exts[10];
    uint32_t enabled_ext_count = 0;

    if (ctx->vk.EnumerateInstanceExtensionProperties(NULL, &ext_count, NULL) == VK_SUCCESS && ext_count > 0) {
        VkExtensionProperties *exts = (VkExtensionProperties *)calloc(ext_count, sizeof(*exts));
        if (!exts) {
            return false;
        }
        if (ctx->vk.EnumerateInstanceExtensionProperties(NULL, &ext_count, exts) == VK_SUCCESS) {
            for (size_t i = 0; i < sizeof(surface_exts) / sizeof(surface_exts[0]); i++) {
                if (has_extension(exts, ext_count, surface_exts[i])) {
                    enabled_exts[enabled_ext_count++] = surface_exts[i];
                    if (strcmp(surface_exts[i], VK_KHR_SURFACE_EXTENSION_NAME) == 0) {
                        ctx->has_surface_ext = true;
                    }
                }
            }
            if (ctx->has_surface_ext &&
                has_extension(exts, ext_count, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME)) {
                enabled_exts[enabled_ext_count++] = VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME;
                ctx->caps2 = true;
                if (has_extension(exts, ext_count, VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME)) {
                    enabled_exts[enabled_ext_count++] = VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME;
                    ctx->surface_maint1_khr = true;
                    ctx->surface_maint1 = true;
                }
                if (has_extension(exts, ext_count, VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME)) {
                    enabled_exts[enabled_ext_count++] = VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME;
                    ctx->surface_maint1_ext = true;
                    ctx->surface_maint1 = true;
                }
            }
        }
        free(exts);
    }

    const char *enabled_layers[1];
    uint32_t enabled_layer_count = 0;
    if (desc->enable_validation && ctx->vk.EnumerateInstanceLayerProperties) {
        uint32_t layer_count = 0;
        if (ctx->vk.EnumerateInstanceLayerProperties(&layer_count, NULL) == VK_SUCCESS && layer_count > 0) {
            VkLayerProperties *layers = (VkLayerProperties *)calloc(layer_count, sizeof(*layers));
            if (layers) {
                if (ctx->vk.EnumerateInstanceLayerProperties(&layer_count, layers) == VK_SUCCESS &&
                    has_layer(layers, layer_count, "VK_LAYER_KHRONOS_validation")) {
                    enabled_layers[enabled_layer_count++] = "VK_LAYER_KHRONOS_validation";
                }
                free(layers);
            }
        }
    }

    uint32_t api_ver = desc->api_version >= VK_API_VERSION_1_3 ? desc->api_version : VK_API_VERSION_1_3;
    VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "wui_tk",
        .applicationVersion = VK_MAKE_VERSION(0, 0, 1),
        .pEngineName = "wui_tk",
        .engineVersion = VK_MAKE_VERSION(0, 0, 1),
        .apiVersion = api_ver,
    };
    VkInstanceCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
        .enabledLayerCount = enabled_layer_count,
        .ppEnabledLayerNames = enabled_layer_count ? enabled_layers : NULL,
        .enabledExtensionCount = enabled_ext_count,
        .ppEnabledExtensionNames = enabled_ext_count ? enabled_exts : NULL,
    };
    if (ctx->vk.CreateInstance(&info, NULL, &ctx->instance) != VK_SUCCESS) {
        return false;
    }
    ctx->owns_instance = true;
    if (!load_instance_fns(ctx)) {
        return false;
    }
    if (!ctx->vk.GetPhysicalDeviceSurfaceCapabilities2KHR) {
        ctx->caps2 = false;
        ctx->surface_maint1 = false;
        ctx->surface_maint1_khr = false;
        ctx->surface_maint1_ext = false;
    }
    return true;
}

typedef struct pd_candidate {
    VkPhysicalDevice pd;
    uint32_t queue_family;
    bool is_software;
    bool has_swapchain;
    bool has_demote;
    bool has_dual_src_blend;
    bool has_maint1;
    bool maint1_is_khr;
    bool has_present_id2;
    bool has_present_wait2;
    bool has_calibrated;
    bool calibrated_is_khr;
    bool has_timing;
    bool has_timing_abs;
    bool has_timing_rel;
    bool has_fifo_latest_ready;
    bool fifo_latest_ready_is_khr;
    bool has_incremental_present;
    bool has_swapchain_flags_caps;
    PFN_vkGetPhysicalDeviceCalibrateableTimeDomainsKHR cal_domains_fn;
    int score;
    char name[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE];
} pd_candidate;

static bool probe_calibrateable_host_domain(
    VkPhysicalDevice pd,
    PFN_vkGetPhysicalDeviceCalibrateableTimeDomainsKHR fn) {
    if (!fn) {
        return false;
    }
    uint32_t count = 0u;
    if (fn(pd, &count, NULL) != VK_SUCCESS || count == 0u) {
        return false;
    }
    VkTimeDomainKHR stack_domains[16];
    VkTimeDomainKHR *domains = stack_domains;
    if (count > 16u) {
        domains = (VkTimeDomainKHR *)calloc(count, sizeof(*domains));
        if (!domains) {
            return false;
        }
    }
    bool found = false;
    if (fn(pd, &count, domains) == VK_SUCCESS) {
        for (uint32_t i = 0u; i < count; i++) {
            if (domains[i] == WUI_TK_VK_HOST_TIME_DOMAIN) {
                found = true;
                break;
            }
        }
    }
    if (domains != stack_domains) {
        free(domains);
    }
    return found;
}

static bool evaluate_physical_device(wui_tk_gpu_context *ctx, VkPhysicalDevice pd,
                                     const wui_tk_gpu_desc *desc, pd_candidate *out) {
    memset(out, 0, sizeof(*out));
    VkPhysicalDeviceProperties props;
    ctx->vk.GetPhysicalDeviceProperties(pd, &props);
    if (props.apiVersion < VK_API_VERSION_1_3) {
        return false;
    }
    bool is_sw = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
    if (is_sw && !desc->allow_software_vulkan) {
        return false;
    }
    if (!wui_tk_str_is_empty(desc->preferred_device_name) &&
        !str_contains_ascii_ci(props.deviceName, desc->preferred_device_name)) {
        return false;
    }

    uint32_t qcount = 0;
    ctx->vk.GetPhysicalDeviceQueueFamilyProperties(pd, &qcount, NULL);
    if (qcount == 0) {
        return false;
    }
    VkQueueFamilyProperties *families = (VkQueueFamilyProperties *)calloc(qcount, sizeof(*families));
    if (!families) {
        return false;
    }
    ctx->vk.GetPhysicalDeviceQueueFamilyProperties(pd, &qcount, families);
    uint32_t gfx_family = UINT32_MAX;
    for (uint32_t i = 0; i < qcount; i++) {
        if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0) {
            gfx_family = i;
            break;
        }
    }
    free(families);
    if (gfx_family == UINT32_MAX) {
        return false;
    }

    bool has_swap = false;
    bool ext_maint1_khr = false;
    bool ext_maint1_ext = false;
    bool ext_pid2 = false;
    bool ext_pwait2 = false;
    bool ext_cal_khr = false;
    bool ext_cal_ext = false;
    bool ext_timing_r3 = false;
    bool ext_flr_khr = false;
    bool ext_flr_ext = false;
    bool ext_incremental = false;
    bool ext_swapchain_flags = false;

    uint32_t ext_count = 0;
    ctx->vk.EnumerateDeviceExtensionProperties(pd, NULL, &ext_count, NULL);
    if (ext_count > 0) {
        VkExtensionProperties *exts = (VkExtensionProperties *)calloc(ext_count, sizeof(*exts));
        if (exts) {
            if (ctx->vk.EnumerateDeviceExtensionProperties(pd, NULL, &ext_count, exts) == VK_SUCCESS) {
                has_swap = has_extension(exts, ext_count, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
                if (has_swap && ctx->surface_maint1) {
                    if (ctx->surface_maint1_khr) {
                        ext_maint1_khr = has_extension(
                            exts, ext_count, VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
                    }
                    if (!ext_maint1_khr && ctx->surface_maint1_ext) {
                        ext_maint1_ext = has_extension(
                            exts, ext_count, VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
                    }
                }
                if (has_swap && ctx->caps2) {
                    ext_pid2 = has_extension(exts, ext_count, VK_KHR_PRESENT_ID_2_EXTENSION_NAME);
                    if (ext_pid2) {
                        ext_pwait2 = has_extension(
                            exts, ext_count, VK_KHR_PRESENT_WAIT_2_EXTENSION_NAME);
                    }
                }
                ext_cal_khr = has_extension(
                    exts, ext_count, VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME);
                if (!ext_cal_khr) {
                    ext_cal_ext = has_extension(
                        exts, ext_count, VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME);
                }
                uint32_t timing_ver = 0u;
                if (has_swap && ctx->caps2 && ext_pid2 && ext_cal_khr &&
                    find_extension(exts, ext_count, VK_EXT_PRESENT_TIMING_EXTENSION_NAME,
                                   &timing_ver) &&
                    timing_ver >= 3u) {
                    ext_timing_r3 = true;
                }
                if (has_swap) {
                    ext_flr_khr = has_extension(
                        exts, ext_count, VK_KHR_PRESENT_MODE_FIFO_LATEST_READY_EXTENSION_NAME);
                    if (!ext_flr_khr) {
                        ext_flr_ext = has_extension(
                            exts, ext_count, VK_EXT_PRESENT_MODE_FIFO_LATEST_READY_EXTENSION_NAME);
                    }
                    ext_incremental = has_extension(
                        exts, ext_count, VK_KHR_INCREMENTAL_PRESENT_EXTENSION_NAME);
                    ext_swapchain_flags = has_extension(
                        exts, ext_count, VK_EXT_MULTISAMPLED_RENDER_TO_SWAPCHAIN_EXTENSION_NAME);
                }
            }
            free(exts);
        }
    }

    /* Chain only feature structs for extensions this physical device advertises. */
    VkPhysicalDeviceSwapchainMaintenance1FeaturesKHR maint1_feat = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_KHR,
    };
    VkPhysicalDevicePresentId2FeaturesKHR pid2_feat = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_2_FEATURES_KHR,
    };
    VkPhysicalDevicePresentWait2FeaturesKHR pwait2_feat = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_2_FEATURES_KHR,
    };
    VkPhysicalDevicePresentTimingFeaturesEXT timing_feat = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_TIMING_FEATURES_EXT,
    };
    VkPhysicalDevicePresentModeFifoLatestReadyFeaturesKHR flr_feat = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_MODE_FIFO_LATEST_READY_FEATURES_KHR,
    };
    VkPhysicalDeviceVulkan13Features v13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
    };
    VkPhysicalDeviceVulkan12Features v12 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .pNext = &v13,
    };
    VkPhysicalDeviceFeatures2 features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
        .pNext = &v12,
    };

    void **tail = &v13.pNext;
    if (ext_maint1_khr || ext_maint1_ext) {
        *tail = &maint1_feat;
        tail = &maint1_feat.pNext;
    }
    if (ext_pid2) {
        *tail = &pid2_feat;
        tail = &pid2_feat.pNext;
    }
    if (ext_pwait2) {
        *tail = &pwait2_feat;
        tail = &pwait2_feat.pNext;
    }
    if (ext_timing_r3) {
        *tail = &timing_feat;
        tail = &timing_feat.pNext;
    }
    if (ext_flr_khr || ext_flr_ext) {
        *tail = &flr_feat;
        tail = &flr_feat.pNext;
    }

    ctx->vk.GetPhysicalDeviceFeatures2(pd, &features);
    if (!v12.timelineSemaphore || !v13.synchronization2 || !v13.dynamicRendering) {
        return false;
    }

    PFN_vkGetPhysicalDeviceCalibrateableTimeDomainsKHR cal_domains_fn = NULL;
    bool has_calibrated = false;
    if (ext_cal_khr || ext_cal_ext) {
        const char *sym = ext_cal_khr
            ? "vkGetPhysicalDeviceCalibrateableTimeDomainsKHR"
            : "vkGetPhysicalDeviceCalibrateableTimeDomainsEXT";
        cal_domains_fn = (PFN_vkGetPhysicalDeviceCalibrateableTimeDomainsKHR)
            ctx->get_instance_proc_addr(ctx->instance, sym);
        has_calibrated = probe_calibrateable_host_domain(pd, cal_domains_fn);
    }

    bool has_maint1 = (ext_maint1_khr || ext_maint1_ext) &&
                      maint1_feat.swapchainMaintenance1 == VK_TRUE;
    bool has_present_id2 = ext_pid2 && pid2_feat.presentId2 == VK_TRUE;
    bool has_present_wait2 = has_present_id2 && ext_pwait2 && pwait2_feat.presentWait2 == VK_TRUE;
    bool has_timing = has_present_id2 && has_calibrated && ext_cal_khr && ext_timing_r3 &&
                      timing_feat.presentTiming == VK_TRUE;
    bool has_timing_abs = has_timing && timing_feat.presentAtAbsoluteTime == VK_TRUE;
    bool has_timing_rel = has_timing && timing_feat.presentAtRelativeTime == VK_TRUE;
    bool has_flr = (ext_flr_khr || ext_flr_ext) &&
                   flr_feat.presentModeFifoLatestReady == VK_TRUE;

    int score = 0;
    if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
        score += 1000;
    } else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
        score += 500;
    } else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU) {
        score += 200;
    } else if (is_sw) {
        score += 10;
    }
    if (has_swap) {
        score += 50;
    }

    out->pd = pd;
    out->queue_family = gfx_family;
    out->is_software = is_sw;
    out->has_swapchain = has_swap;
    out->has_demote = v13.shaderDemoteToHelperInvocation == VK_TRUE;
    out->has_dual_src_blend = features.features.dualSrcBlend == VK_TRUE;
    out->has_maint1 = has_maint1;
    out->maint1_is_khr = ext_maint1_khr;
    out->has_present_id2 = has_present_id2;
    out->has_present_wait2 = has_present_wait2;
    out->has_calibrated = has_calibrated;
    out->calibrated_is_khr = ext_cal_khr;
    out->has_timing = has_timing;
    out->has_timing_abs = has_timing_abs;
    out->has_timing_rel = has_timing_rel;
    out->has_fifo_latest_ready = has_flr;
    out->fifo_latest_ready_is_khr = ext_flr_khr;
    out->has_incremental_present = ext_incremental;
    out->has_swapchain_flags_caps = ext_swapchain_flags;
    out->cal_domains_fn = has_calibrated ? cal_domains_fn : NULL;
    out->score = score;
    memcpy(out->name, props.deviceName, sizeof(out->name));
    out->name[sizeof(out->name) - 1] = '\0';
    return true;
}

static bool create_owned_device(wui_tk_gpu_context *ctx, const wui_tk_gpu_desc *desc) {
    uint32_t count = 0;
    if (ctx->vk.EnumeratePhysicalDevices(ctx->instance, &count, NULL) != VK_SUCCESS || count == 0) {
        return false;
    }
    VkPhysicalDevice *devices = (VkPhysicalDevice *)calloc(count, sizeof(*devices));
    if (!devices) {
        return false;
    }
    VkResult vr = ctx->vk.EnumeratePhysicalDevices(ctx->instance, &count, devices);
    if (vr != VK_SUCCESS && vr != VK_INCOMPLETE) {
        free(devices);
        return false;
    }

    pd_candidate best = {0};
    bool found = false;

    /* If a borrowed physical device was supplied, evaluate it exclusively. */
    if (desc->vk_physical_device) {
        VkPhysicalDevice borrowed_pd = (VkPhysicalDevice)desc->vk_physical_device;
        found = evaluate_physical_device(ctx, borrowed_pd, desc, &best);
    } else {
        for (uint32_t i = 0; i < count; i++) {
            pd_candidate cand;
            if (evaluate_physical_device(ctx, devices[i], desc, &cand)) {
                if (!found || cand.score > best.score) {
                    best = cand;
                    found = true;
                }
            }
        }
        /* Retry ignoring preferred_device_name if nothing matched and software fallback is allowed. */
        if (!found && desc->allow_software_vulkan && !wui_tk_str_is_empty(desc->preferred_device_name)) {
            wui_tk_gpu_desc relaxed = *desc;
            relaxed.preferred_device_name = wui_tk_str_from(NULL, 0);
            for (uint32_t i = 0; i < count; i++) {
                pd_candidate cand;
                if (evaluate_physical_device(ctx, devices[i], &relaxed, &cand)) {
                    if (!found || cand.score > best.score) {
                        best = cand;
                        found = true;
                    }
                }
            }
        }
    }
    free(devices);
    if (!found) {
        return false;
    }

    ctx->physical_device = best.pd;
    ctx->graphics_queue_family = best.queue_family;
    ctx->is_software = best.is_software;
    ctx->has_swapchain_ext = best.has_swapchain;
    ctx->has_dual_src_blend = best.has_dual_src_blend;
    snprintf(ctx->description, sizeof(ctx->description), "Vulkan: %.240s", best.name);

    float priority = 1.0f;
    VkDeviceQueueCreateInfo qinfo = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = best.queue_family,
        .queueCount = 1,
        .pQueuePriorities = &priority,
    };

    VkPhysicalDeviceSwapchainMaintenance1FeaturesKHR maint1_feat = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_KHR,
        .swapchainMaintenance1 = VK_TRUE,
    };
    VkPhysicalDevicePresentId2FeaturesKHR pid2_feat = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_2_FEATURES_KHR,
        .presentId2 = VK_TRUE,
    };
    VkPhysicalDevicePresentWait2FeaturesKHR pwait2_feat = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_2_FEATURES_KHR,
        .presentWait2 = VK_TRUE,
    };
    VkPhysicalDevicePresentTimingFeaturesEXT timing_feat = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_TIMING_FEATURES_EXT,
        .presentTiming = VK_TRUE,
        .presentAtAbsoluteTime = best.has_timing_abs ? VK_TRUE : VK_FALSE,
        .presentAtRelativeTime = best.has_timing_rel ? VK_TRUE : VK_FALSE,
    };
    VkPhysicalDevicePresentModeFifoLatestReadyFeaturesKHR flr_feat = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_MODE_FIFO_LATEST_READY_FEATURES_KHR,
        .presentModeFifoLatestReady = VK_TRUE,
    };
    VkPhysicalDeviceVulkan13Features v13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .synchronization2 = VK_TRUE,
        .dynamicRendering = VK_TRUE,
        .shaderDemoteToHelperInvocation = best.has_demote ? VK_TRUE : VK_FALSE,
    };
    VkPhysicalDeviceVulkan12Features v12 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .pNext = &v13,
        .timelineSemaphore = VK_TRUE,
    };
    VkPhysicalDeviceFeatures2 enabled_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
        .pNext = &v12,
    };
    enabled_features.features.dualSrcBlend = best.has_dual_src_blend ? VK_TRUE : VK_FALSE;

    const char *exts[8];
    uint32_t ext_count = 0u;
    void **tail = &v13.pNext;

    if (best.has_swapchain) {
        exts[ext_count++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    }
    if (best.has_maint1) {
        exts[ext_count++] = best.maint1_is_khr
            ? VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME
            : VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME;
        *tail = &maint1_feat;
        tail = &maint1_feat.pNext;
    }
    if (best.has_present_id2) {
        exts[ext_count++] = VK_KHR_PRESENT_ID_2_EXTENSION_NAME;
        *tail = &pid2_feat;
        tail = &pid2_feat.pNext;
    }
    if (best.has_present_wait2) {
        exts[ext_count++] = VK_KHR_PRESENT_WAIT_2_EXTENSION_NAME;
        *tail = &pwait2_feat;
        tail = &pwait2_feat.pNext;
    }
    if (best.has_calibrated) {
        exts[ext_count++] = best.calibrated_is_khr
            ? VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME
            : VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME;
    }
    if (best.has_timing) {
        exts[ext_count++] = VK_EXT_PRESENT_TIMING_EXTENSION_NAME;
        *tail = &timing_feat;
        tail = &timing_feat.pNext;
    }
    if (best.has_fifo_latest_ready) {
        exts[ext_count++] = best.fifo_latest_ready_is_khr
            ? VK_KHR_PRESENT_MODE_FIFO_LATEST_READY_EXTENSION_NAME
            : VK_EXT_PRESENT_MODE_FIFO_LATEST_READY_EXTENSION_NAME;
        *tail = &flr_feat;
        tail = &flr_feat.pNext;
    }
    if (best.has_incremental_present) {
        exts[ext_count++] = VK_KHR_INCREMENTAL_PRESENT_EXTENSION_NAME;
    }

    VkDeviceCreateInfo dinfo = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = &enabled_features,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &qinfo,
        .enabledExtensionCount = ext_count,
        .ppEnabledExtensionNames = ext_count > 0u ? exts : NULL,
    };
    if (ctx->vk.CreateDevice(ctx->physical_device, &dinfo, NULL, &ctx->device) != VK_SUCCESS) {
        return false;
    }
    ctx->owns_device = true;
    if (!load_device_fns(ctx)) {
        PFN_vkDestroyDevice destroy_dev =
            (PFN_vkDestroyDevice)ctx->vk.GetDeviceProcAddr(ctx->device, "vkDestroyDevice");
        if (destroy_dev) {
            destroy_dev(ctx->device, NULL);
        }
        ctx->device = VK_NULL_HANDLE;
        return false;
    }

    /* Resolve EXT entry points into the canonical KHR slots when only EXT was enabled. */
    if (best.has_maint1) {
        if (!best.maint1_is_khr) {
            ctx->vk.ReleaseSwapchainImagesKHR = (PFN_vkReleaseSwapchainImagesKHR)
                ctx->vk.GetDeviceProcAddr(ctx->device, "vkReleaseSwapchainImagesEXT");
        }
    } else {
        ctx->vk.ReleaseSwapchainImagesKHR = NULL;
    }
    if (best.has_calibrated) {
        ctx->vk.GetPhysicalDeviceCalibrateableTimeDomainsKHR = best.cal_domains_fn;
        if (!best.calibrated_is_khr) {
            ctx->vk.GetCalibratedTimestampsKHR = (PFN_vkGetCalibratedTimestampsKHR)
                ctx->vk.GetDeviceProcAddr(ctx->device, "vkGetCalibratedTimestampsEXT");
        }
    } else {
        ctx->vk.GetCalibratedTimestampsKHR = NULL;
    }
    if (!best.has_present_wait2) {
        ctx->vk.WaitForPresent2KHR = NULL;
    }
    if (!best.has_timing) {
        ctx->vk.SetSwapchainPresentTimingQueueSizeEXT = NULL;
        ctx->vk.GetSwapchainTimingPropertiesEXT = NULL;
        ctx->vk.GetSwapchainTimeDomainPropertiesEXT = NULL;
        ctx->vk.GetPastPresentationTimingEXT = NULL;
    }

    ctx->maint1 = best.has_maint1 && ctx->caps2 && ctx->surface_maint1 &&
                  ctx->vk.GetPhysicalDeviceSurfaceCapabilities2KHR != NULL &&
                  ctx->vk.CreateFence != NULL && ctx->vk.DestroyFence != NULL &&
                  ctx->vk.ResetFences != NULL && ctx->vk.GetFenceStatus != NULL &&
                  ctx->vk.WaitForFences != NULL && ctx->vk.ReleaseSwapchainImagesKHR != NULL;
    ctx->calibrated = best.has_calibrated &&
                      ctx->vk.GetPhysicalDeviceCalibrateableTimeDomainsKHR != NULL &&
                      ctx->vk.GetCalibratedTimestampsKHR != NULL;
    ctx->present_id2 = best.has_present_id2 && ctx->caps2 &&
                       ctx->vk.GetPhysicalDeviceSurfaceCapabilities2KHR != NULL;
    ctx->present_wait2 = best.has_present_wait2 && ctx->present_id2 &&
                         ctx->vk.WaitForPresent2KHR != NULL;
    ctx->timing = best.has_timing && ctx->present_id2 && ctx->calibrated &&
                  best.calibrated_is_khr &&
                  ctx->vk.SetSwapchainPresentTimingQueueSizeEXT != NULL &&
                  ctx->vk.GetSwapchainTimingPropertiesEXT != NULL &&
                  ctx->vk.GetSwapchainTimeDomainPropertiesEXT != NULL &&
                  ctx->vk.GetPastPresentationTimingEXT != NULL;
    ctx->timing_abs = ctx->timing && best.has_timing_abs;
    ctx->timing_rel = ctx->timing && best.has_timing_rel;
    ctx->fifo_latest_ready = best.has_fifo_latest_ready;
    ctx->incremental_present = best.has_incremental_present;
    ctx->has_swapchain_flags_caps = best.has_swapchain_flags_caps;

    ctx->vk.GetDeviceQueue(ctx->device, ctx->graphics_queue_family, 0, &ctx->graphics_queue);
    return true;
}

static bool adopt_borrowed_device(wui_tk_gpu_context *ctx, const wui_tk_gpu_desc *desc) {
    ctx->physical_device = (VkPhysicalDevice)desc->vk_physical_device;
    ctx->device = (VkDevice)desc->vk_device;
    ctx->graphics_queue_family = desc->graphics_queue_family;
    ctx->owns_device = false;
    ctx->has_swapchain_ext = true;
    ctx->has_dual_src_blend = false;

    /* Borrowed devices use the legacy swapchain path because wui_tk cannot inspect which
     * extensions or features the embedder enabled on the device. */
    ctx->caps2 = false;
    ctx->surface_maint1 = false;
    ctx->surface_maint1_khr = false;
    ctx->surface_maint1_ext = false;
    ctx->maint1 = false;
    ctx->present_id2 = false;
    ctx->present_wait2 = false;
    ctx->timing = false;
    ctx->timing_abs = false;
    ctx->timing_rel = false;
    ctx->calibrated = false;
    ctx->fifo_latest_ready = false;
    ctx->incremental_present = false;
    ctx->has_swapchain_flags_caps = false;

    if ((desc->flags & WUI_TK_GPU_FLAG_BORROWED_DUAL_SRC_BLEND) != 0u &&
        ctx->physical_device && ctx->vk.GetPhysicalDeviceFeatures2) {
        VkPhysicalDeviceFeatures2 features2 = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
        };
        ctx->vk.GetPhysicalDeviceFeatures2(ctx->physical_device, &features2);
        ctx->has_dual_src_blend = (features2.features.dualSrcBlend == VK_TRUE);
    }

    if (!load_device_fns(ctx)) {
        return false;
    }
    ctx->vk.ReleaseSwapchainImagesKHR = NULL;
    ctx->vk.GetCalibratedTimestampsKHR = NULL;
    ctx->vk.WaitForPresent2KHR = NULL;
    ctx->vk.SetSwapchainPresentTimingQueueSizeEXT = NULL;
    ctx->vk.GetSwapchainTimingPropertiesEXT = NULL;
    ctx->vk.GetSwapchainTimeDomainPropertiesEXT = NULL;
    ctx->vk.GetPastPresentationTimingEXT = NULL;
    if (desc->vk_graphics_queue) {
        ctx->graphics_queue = (VkQueue)desc->vk_graphics_queue;
    } else {
        ctx->vk.GetDeviceQueue(ctx->device, ctx->graphics_queue_family, 0, &ctx->graphics_queue);
    }

    if (ctx->physical_device && ctx->vk.GetPhysicalDeviceProperties) {
        VkPhysicalDeviceProperties props;
        ctx->vk.GetPhysicalDeviceProperties(ctx->physical_device, &props);
        ctx->is_software = (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU);
        snprintf(ctx->description, sizeof(ctx->description), "Vulkan (borrowed): %.230s", props.deviceName);
    } else {
        snprintf(ctx->description, sizeof(ctx->description), "Vulkan (borrowed)");
    }
    return true;
}

bool wui_tk_vk_is_srgb_format(VkFormat format) {
    return format == VK_FORMAT_B8G8R8A8_SRGB ||
           format == VK_FORMAT_R8G8B8A8_SRGB ||
           format == VK_FORMAT_B8G8R8_SRGB ||
           format == VK_FORMAT_R8G8B8_SRGB;
}

uint32_t wui_tk_vk_memory_type(wui_tk_gpu_context *ctx, uint32_t type_bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < ctx->mem_props.memoryTypeCount; i++) {
        if ((type_bits & (1u << i)) != 0u &&
            (ctx->mem_props.memoryTypes[i].propertyFlags & want) == want) {
            return i;
        }
    }
    return UINT32_MAX;
}

static size_t page_round_bytes(size_t bytes) {
    const size_t page = 4096u;
    if (bytes > SIZE_MAX - (page - 1u)) {
        return bytes;
    }
    return (bytes + (page - 1u)) & ~(page - 1u);
}

static size_t align_up_size(size_t value, size_t align) {
    if (align <= 1u) {
        return value;
    }
    size_t rem = value % align;
    return rem == 0u ? value : (value + (align - rem));
}

void wui_tk_vk_buffer_destroy(wui_tk_gpu_context *ctx, wui_tk_vk_buffer *buf) {
    if (!ctx || !ctx->device || !buf) {
        return;
    }
    if (buf->mapped && buf->memory) {
        ctx->vk.UnmapMemory(ctx->device, buf->memory);
    }
    if (buf->buffer) {
        ctx->vk.DestroyBuffer(ctx->device, buf->buffer, NULL);
    }
    if (buf->memory) {
        ctx->vk.FreeMemory(ctx->device, buf->memory, NULL);
    }
    memset(buf, 0, sizeof(*buf));
}

static bool vk_buffer_alloc(wui_tk_gpu_context *ctx, wui_tk_vk_buffer *buf, size_t cap,
                            VkBufferUsageFlags usage, bool prefer_cached) {
    wui_tk_vk_buffer_destroy(ctx, buf);

    VkBufferCreateInfo binfo = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = (VkDeviceSize)cap,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (ctx->vk.CreateBuffer(ctx->device, &binfo, NULL, &buf->buffer) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements reqs;
    ctx->vk.GetBufferMemoryRequirements(ctx->device, buf->buffer, &reqs);

    uint32_t mem_type = UINT32_MAX;
    bool coherent = true;
    if (prefer_cached) {
        mem_type = wui_tk_vk_memory_type(
            ctx, reqs.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
            VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
        if (mem_type == UINT32_MAX) {
            mem_type = wui_tk_vk_memory_type(
                ctx, reqs.memoryTypeBits,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
            if (mem_type != UINT32_MAX) {
                coherent = false;
            }
        }
    }
    if (mem_type == UINT32_MAX) {
        mem_type = wui_tk_vk_memory_type(
            ctx, reqs.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        coherent = true;
    }
    if (mem_type == UINT32_MAX) {
        wui_tk_vk_buffer_destroy(ctx, buf);
        return false;
    }
    VkMemoryAllocateInfo minfo = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = reqs.size,
        .memoryTypeIndex = mem_type,
    };
    if (ctx->vk.AllocateMemory(ctx->device, &minfo, NULL, &buf->memory) != VK_SUCCESS ||
        ctx->vk.BindBufferMemory(ctx->device, buf->buffer, buf->memory, 0) != VK_SUCCESS ||
        ctx->vk.MapMemory(ctx->device, buf->memory, 0, VK_WHOLE_SIZE, 0, &buf->mapped) != VK_SUCCESS) {
        wui_tk_vk_buffer_destroy(ctx, buf);
        return false;
    }
    buf->capacity = cap;
    buf->handle_gen = ++ctx->next_handle_gen;
    buf->is_coherent = coherent;
    return true;
}

bool wui_tk_vk_buffer_ensure(wui_tk_gpu_context *ctx, wui_tk_vk_buffer *buf, size_t bytes,
                             VkBufferUsageFlags usage) {
    if (bytes < 64u) {
        bytes = 64u;
    }
    if (buf->buffer && buf->capacity >= bytes) {
        return true;
    }
    size_t cap = buf->capacity ? buf->capacity : 4096u;
    while (cap < bytes) {
        if (cap > SIZE_MAX / 2u) {
            cap = bytes;
            break;
        }
        cap *= 2u;
    }
    return vk_buffer_alloc(ctx, buf, cap, usage, false);
}

bool wui_tk_vk_buffer_ensure_staging(wui_tk_gpu_context *ctx, wui_tk_vk_buffer *buf, size_t bytes) {
    if (bytes < 64u) {
        bytes = 64u;
    }
    if (buf->buffer && buf->capacity >= bytes) {
        return true;
    }
    size_t cap;
    if (bytes >= 65536u) {
        cap = page_round_bytes(bytes);
    } else {
        cap = buf->capacity ? buf->capacity : 4096u;
        while (cap < bytes) {
            cap *= 2u;
        }
    }
    return vk_buffer_alloc(ctx, buf, cap, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false);
}

bool wui_tk_vk_buffer_ensure_readback(wui_tk_gpu_context *ctx, wui_tk_vk_buffer *buf, size_t bytes) {
    if (bytes < 64u) {
        bytes = 64u;
    }
    if (buf->buffer && buf->capacity >= bytes) {
        return true;
    }
    size_t cap;
    if (bytes >= 65536u) {
        cap = page_round_bytes(bytes);
    } else {
        cap = buf->capacity ? buf->capacity : 4096u;
        while (cap < bytes) {
            cap *= 2u;
        }
    }
    return vk_buffer_alloc(ctx, buf, cap, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
}

void wui_tk_vk_buffer_invalidate(wui_tk_gpu_context *ctx, const wui_tk_vk_buffer *buf) {
    if (!ctx || !buf || buf->is_coherent || !buf->memory) {
        return;
    }
    VkMappedMemoryRange range = {
        .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
        .memory = buf->memory,
        .offset = 0u,
        .size = VK_WHOLE_SIZE,
    };
    (void)ctx->vk.InvalidateMappedMemoryRanges(ctx->device, 1u, &range);
}

bool wui_tk_vk_create_image_2d(wui_tk_gpu_context *ctx, uint32_t width, uint32_t height,
                               VkFormat format, VkImageUsageFlags usage,
                               wui_tk_vk_image_slot *out_slot) {
    memset(out_slot, 0, sizeof(*out_slot));
    if (width > ctx->max_image_dim || height > ctx->max_image_dim) {
        return false;
    }
    VkImageCreateInfo iinfo = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = format,
        .extent = { width, height, 1u },
        .mipLevels = 1u,
        .arrayLayers = 1u,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (ctx->vk.CreateImage(ctx->device, &iinfo, NULL, &out_slot->image) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements reqs;
    ctx->vk.GetImageMemoryRequirements(ctx->device, out_slot->image, &reqs);
    uint32_t mem_type = wui_tk_vk_memory_type(ctx, reqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mem_type == UINT32_MAX) {
        mem_type = wui_tk_vk_memory_type(ctx, reqs.memoryTypeBits, 0);
    }
    if (mem_type == UINT32_MAX) {
        wui_tk_vk_destroy_image_slot(ctx, out_slot);
        return false;
    }
    VkMemoryAllocateInfo minfo = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = reqs.size,
        .memoryTypeIndex = mem_type,
    };
    if (ctx->vk.AllocateMemory(ctx->device, &minfo, NULL, &out_slot->memory) != VK_SUCCESS ||
        ctx->vk.BindImageMemory(ctx->device, out_slot->image, out_slot->memory, 0) != VK_SUCCESS) {
        wui_tk_vk_destroy_image_slot(ctx, out_slot);
        return false;
    }
    VkImageViewCreateInfo vinfo = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = out_slot->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = format,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u },
    };
    if (ctx->vk.CreateImageView(ctx->device, &vinfo, NULL, &out_slot->view) != VK_SUCCESS) {
        wui_tk_vk_destroy_image_slot(ctx, out_slot);
        return false;
    }
    out_slot->format = format;
    out_slot->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    out_slot->width = width;
    out_slot->height = height;
    out_slot->handle_gen = ++ctx->next_handle_gen;
    out_slot->live = true;
    return true;
}

void wui_tk_vk_destroy_image_slot(wui_tk_gpu_context *ctx, wui_tk_vk_image_slot *slot) {
    if (!slot) {
        return;
    }
    free(slot->pending_pixels);
    if (ctx && ctx->device && !slot->external) {
        if (slot->view) {
            ctx->vk.DestroyImageView(ctx->device, slot->view, NULL);
        }
        if (slot->image) {
            ctx->vk.DestroyImage(ctx->device, slot->image, NULL);
        }
        if (slot->memory) {
            ctx->vk.FreeMemory(ctx->device, slot->memory, NULL);
        }
    }
    memset(slot, 0, sizeof(*slot));
}

bool wui_tk_vk_retire_image_resources(wui_tk_gpu_context *ctx, uint64_t retire_serial,
                                      VkImage image, VkDeviceMemory memory, VkImageView view,
                                      bool external) {
    if (!image && !view && !memory) {
        return true;
    }
    if (!WUI_TK_GROW(ctx->retiring, ctx->retiring_cap, ctx->retiring_count + 1u)) {
        return false;
    }
    ctx->retiring[ctx->retiring_count++] = (wui_tk_vk_retired_image){
        .retire_after_serial = retire_serial,
        .image = image,
        .memory = memory,
        .view = view,
        .external = external,
    };
    return true;
}

void wui_tk_vk_record_image_barrier(wui_tk_gpu_context *ctx, VkCommandBuffer cmd,
                                    VkImage image, VkImageLayout old_layout, VkImageLayout new_layout,
                                    VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                                    VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
    VkImageMemoryBarrier2 barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = src_stage,
        .srcAccessMask = src_access,
        .dstStageMask = dst_stage,
        .dstAccessMask = dst_access,
        .oldLayout = old_layout,
        .newLayout = new_layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u },
    };
    VkDependencyInfo dep = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1u,
        .pImageMemoryBarriers = &barrier,
    };
    ctx->vk.CmdPipelineBarrier2(cmd, &dep);
}

static bool upload_fallback_images(wui_tk_gpu_context *ctx) {
    const uint8_t white_px[4] = { 255u, 255u, 255u, 255u };
    const uint8_t zero_r8[1] = { 0u };
    const uint8_t zero_rgba[4] = { 0u, 0u, 0u, 0u };

    wui_tk_vk_image_slot *slots[3] = {
        &ctx->fallback_white,
        &ctx->fallback_r8,
        &ctx->fallback_rgba_zero,
    };
    const uint8_t *payloads[3] = { white_px, zero_r8, zero_rgba };
    const size_t sizes[3] = { sizeof(white_px), sizeof(zero_r8), sizeof(zero_rgba) };

    size_t align = (size_t)ctx->copy_offset_align;
    if (align < 16u) {
        align = 16u;
    }
    size_t offsets[3] = { 0u, 0u, 0u };
    size_t total = 0u;
    for (uint32_t i = 0u; i < 3u; i++) {
        total = align_up_size(total, align);
        offsets[i] = total;
        total += sizes[i];
    }

    wui_tk_vk_buffer stage = {0};
    if (!vk_buffer_alloc(ctx, &stage, total < 64u ? 64u : total,
                         VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false)) {
        return false;
    }
    for (uint32_t i = 0u; i < 3u; i++) {
        memcpy((uint8_t *)stage.mapped + offsets[i], payloads[i], sizes[i]);
    }

    VkCommandBuffer cmd = ctx->slots[0].cmd;
    if (ctx->vk.ResetCommandPool(ctx->device, ctx->slots[0].cmd_pool, 0) != VK_SUCCESS) {
        wui_tk_vk_buffer_destroy(ctx, &stage);
        return false;
    }
    VkCommandBufferBeginInfo binfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (ctx->vk.BeginCommandBuffer(cmd, &binfo) != VK_SUCCESS) {
        wui_tk_vk_buffer_destroy(ctx, &stage);
        return false;
    }

    VkImageMemoryBarrier2 pre_barriers[3];
    VkImageMemoryBarrier2 post_barriers[3];
    for (uint32_t i = 0u; i < 3u; i++) {
        pre_barriers[i] = (VkImageMemoryBarrier2){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
            .srcAccessMask = 0,
            .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = slots[i]->image,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u },
        };
        post_barriers[i] = (VkImageMemoryBarrier2){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            .dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = slots[i]->image,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u },
        };
    }

    VkDependencyInfo pre_dep = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 3u,
        .pImageMemoryBarriers = pre_barriers,
    };
    ctx->vk.CmdPipelineBarrier2(cmd, &pre_dep);

    for (uint32_t i = 0u; i < 3u; i++) {
        VkBufferImageCopy region = {
            .bufferOffset = (VkDeviceSize)offsets[i],
            .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
            .imageExtent = { slots[i]->width, slots[i]->height, 1u },
        };
        ctx->vk.CmdCopyBufferToImage(cmd, stage.buffer, slots[i]->image,
                                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);
    }

    VkDependencyInfo post_dep = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 3u,
        .pImageMemoryBarriers = post_barriers,
    };
    ctx->vk.CmdPipelineBarrier2(cmd, &post_dep);

    if (ctx->vk.EndCommandBuffer(cmd) != VK_SUCCESS) {
        wui_tk_vk_buffer_destroy(ctx, &stage);
        return false;
    }

    uint64_t serial = ctx->next_serial++;
    VkCommandBufferSubmitInfo cinfo = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = cmd,
    };
    VkSemaphoreSubmitInfo sig = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = ctx->frame_semaphore,
        .value = serial,
        .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
    };
    VkSubmitInfo2 sinfo = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .commandBufferInfoCount = 1u,
        .pCommandBufferInfos = &cinfo,
        .signalSemaphoreInfoCount = 1u,
        .pSignalSemaphoreInfos = &sig,
    };
    bool ok = wui_tk_vk_queue_submit(ctx, &sinfo);
    if (ok) {
        ctx->submitted_serial = serial;
        ok = wui_tk_gpu_wait_serial(ctx, serial, UINT64_MAX);
        for (uint32_t i = 0u; i < 3u; i++) {
            slots[i]->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
    }
    wui_tk_vk_buffer_destroy(ctx, &stage);
    return ok;
}

VkPipeline wui_tk_vk_get_pipeline(wui_tk_gpu_context *ctx, VkFormat format) {
    for (uint32_t i = 0; i < ctx->pipeline_count; i++) {
        if (ctx->pipelines[i].format == format) {
            return ctx->pipelines[i].pipeline;
        }
    }

    if (ctx->pipeline_cache == VK_NULL_HANDLE) {
        VkPipelineCacheCreateInfo pcinfo = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
        };
        (void)ctx->vk.CreatePipelineCache(ctx->device, &pcinfo, NULL, &ctx->pipeline_cache);
    }

    const uint32_t *frag_code = ctx->has_dual_src_blend ? ui_scene_frag_dual_spv : ui_scene_frag_spv;
    size_t frag_size = ctx->has_dual_src_blend ? ui_scene_frag_dual_spv_size : ui_scene_frag_spv_size;

    VkShaderModule vert = VK_NULL_HANDLE;
    VkShaderModule frag = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo vinfo = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = ui_scene_vert_spv_size,
        .pCode = ui_scene_vert_spv,
    };
    VkShaderModuleCreateInfo finfo = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = frag_size,
        .pCode = frag_code,
    };
    if (ctx->vk.CreateShaderModule(ctx->device, &vinfo, NULL, &vert) != VK_SUCCESS ||
        ctx->vk.CreateShaderModule(ctx->device, &finfo, NULL, &frag) != VK_SUCCESS) {
        if (vert) {
            ctx->vk.DestroyShaderModule(ctx->device, vert, NULL);
        }
        if (frag) {
            ctx->vk.DestroyShaderModule(ctx->device, frag, NULL);
        }
        return VK_NULL_HANDLE;
    }

    uint32_t srgb_encode = wui_tk_vk_is_srgb_format(format) ? 1u : 0u;
    VkSpecializationMapEntry spec_entry = {
        .constantID = 0u,
        .offset = 0u,
        .size = sizeof(srgb_encode),
    };
    VkSpecializationInfo spec_info = {
        .mapEntryCount = 1u,
        .pMapEntries = &spec_entry,
        .dataSize = sizeof(srgb_encode),
        .pData = &srgb_encode,
    };

    VkPipelineShaderStageCreateInfo stages[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = vert,
            .pName = "main",
        },
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = frag,
            .pName = "main",
            .pSpecializationInfo = &spec_info,
        },
    };

    VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
    };
    VkPipelineInputAssemblyStateCreateInfo input_assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
    };
    VkPipelineViewportStateCreateInfo viewport_state = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1u,
        .scissorCount = 1u,
    };
    VkPipelineRasterizationStateCreateInfo raster = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    VkPipelineDepthStencilStateCreateInfo depth_stencil = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
    };
    VkPipelineColorBlendAttachmentState blend_att = {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = ctx->has_dual_src_blend
            ? VK_BLEND_FACTOR_ONE
            : VK_BLEND_FACTOR_SRC_ALPHA,
        .dstColorBlendFactor = ctx->has_dual_src_blend
            ? VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR
            : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = ctx->has_dual_src_blend
            ? VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA
            : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendStateCreateInfo color_blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1u,
        .pAttachments = &blend_att,
    };
    static const VkDynamicState dyn_states[2] = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR,
    };
    VkPipelineDynamicStateCreateInfo dyn_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2u,
        .pDynamicStates = dyn_states,
    };
    VkPipelineRenderingCreateInfo rendering = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = 1u,
        .pColorAttachmentFormats = &format,
    };
    VkGraphicsPipelineCreateInfo pinfo = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext = &rendering,
        .stageCount = 2u,
        .pStages = stages,
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pViewportState = &viewport_state,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pDepthStencilState = &depth_stencil,
        .pColorBlendState = &color_blend,
        .pDynamicState = &dyn_info,
        .layout = ctx->pipeline_layout,
    };

    VkPipeline pipeline = VK_NULL_HANDLE;
    VkResult res = ctx->vk.CreateGraphicsPipelines(
        ctx->device, ctx->pipeline_cache, 1u, &pinfo, NULL, &pipeline);
    ctx->vk.DestroyShaderModule(ctx->device, frag, NULL);
    ctx->vk.DestroyShaderModule(ctx->device, vert, NULL);
    if (res != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }

    if (!WUI_TK_GROW(ctx->pipelines, ctx->pipeline_cap, ctx->pipeline_count + 1u)) {
        ctx->vk.DestroyPipeline(ctx->device, pipeline, NULL);
        return VK_NULL_HANDLE;
    }
    ctx->pipelines[ctx->pipeline_count++] = (wui_tk_vk_pipeline_entry){
        .format = format,
        .pipeline = pipeline,
    };
#if defined(__GLIBC__) && !defined(WUI_TK_VK_ASAN_ACTIVE)
    /* Shader compiler scratch allocations can leave tens of MiB in glibc arenas once compiled. */
    (void)malloc_trim(0);
#endif
    return pipeline;
}

static bool create_shared_objects(wui_tk_gpu_context *ctx) {
    VkDevice dev = ctx->device;

    VkSemaphoreTypeCreateInfo tinfo = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
        .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
        .initialValue = 0u,
    };
    VkSemaphoreCreateInfo sinfo = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = &tinfo,
    };
    if (ctx->vk.CreateSemaphore(dev, &sinfo, NULL, &ctx->frame_semaphore) != VK_SUCCESS) {
        return false;
    }

    VkSamplerCreateInfo samp = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    if (ctx->vk.CreateSampler(dev, &samp, NULL, &ctx->linear_sampler) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetLayoutBinding bindings[6] = {
        { 0u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_VERTEX_BIT, NULL },
        { 1u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_VERTEX_BIT, NULL },
        { 2u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_FRAGMENT_BIT, NULL },
        { 5u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u, VK_SHADER_STAGE_FRAGMENT_BIT, NULL },
        { 6u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, WUI_TK_VK_TEXTURE_ARRAY_COUNT, VK_SHADER_STAGE_FRAGMENT_BIT, NULL },
        { 7u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u, VK_SHADER_STAGE_FRAGMENT_BIT, NULL },
    };
    VkDescriptorSetLayoutCreateInfo dinfo = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 6u,
        .pBindings = bindings,
    };
    if (ctx->vk.CreateDescriptorSetLayout(dev, &dinfo, NULL, &ctx->desc_layout) != VK_SUCCESS) {
        return false;
    }

    VkPushConstantRange pcr = {
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        .offset = 0u,
        .size = sizeof(wui_tk_push_constants),
    };
    VkPipelineLayoutCreateInfo plinfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1u,
        .pSetLayouts = &ctx->desc_layout,
        .pushConstantRangeCount = 1u,
        .pPushConstantRanges = &pcr,
    };
    if (ctx->vk.CreatePipelineLayout(dev, &plinfo, NULL, &ctx->pipeline_layout) != VK_SUCCESS) {
        return false;
    }

    for (uint32_t i = 0; i < WUI_TK_VK_FRAME_SLOTS; i++) {
        wui_tk_vk_frame_slot *slot = &ctx->slots[i];
        VkCommandPoolCreateInfo cpinfo = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
            .queueFamilyIndex = ctx->graphics_queue_family,
        };
        if (ctx->vk.CreateCommandPool(dev, &cpinfo, NULL, &slot->cmd_pool) != VK_SUCCESS) {
            return false;
        }
        VkCommandBufferAllocateInfo cbinfo = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = slot->cmd_pool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1u,
        };
        if (ctx->vk.AllocateCommandBuffers(dev, &cbinfo, &slot->cmd) != VK_SUCCESS) {
            return false;
        }
        VkDescriptorPoolSize sizes[2] = {
            { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3u },
            { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2u + WUI_TK_VK_TEXTURE_ARRAY_COUNT },
        };
        VkDescriptorPoolCreateInfo dpinfo = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets = 1u,
            .poolSizeCount = 2u,
            .pPoolSizes = sizes,
        };
        if (ctx->vk.CreateDescriptorPool(dev, &dpinfo, NULL, &slot->desc_pool) != VK_SUCCESS) {
            return false;
        }
        VkDescriptorSetAllocateInfo dsinfo = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = slot->desc_pool,
            .descriptorSetCount = 1u,
            .pSetLayouts = &ctx->desc_layout,
        };
        if (ctx->vk.AllocateDescriptorSets(dev, &dsinfo, &slot->desc_set) != VK_SUCCESS) {
            return false;
        }
    }

    if (!wui_tk_vk_create_image_2d(
            ctx, 1u, 1u, VK_FORMAT_R8G8B8A8_UNORM,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &ctx->fallback_white) ||
        !wui_tk_vk_create_image_2d(
            ctx, 1u, 1u, VK_FORMAT_R8_UNORM,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &ctx->fallback_r8) ||
        !wui_tk_vk_create_image_2d(
            ctx, 1u, 1u, VK_FORMAT_R8G8B8A8_UNORM,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &ctx->fallback_rgba_zero)) {
        return false;
    }

    if (!upload_fallback_images(ctx)) {
        return false;
    }

    if (wui_tk_slot_pool_init(&ctx->image_pool, 32u) != WUI_TK_OK) {
        return false;
    }
    return true;
}

wui_tk_gpu_context *wui_tk_gpu_create(const wui_tk_gpu_desc *desc) {
    wui_tk_gpu_desc cfg = {0};
    if (desc) {
        cfg = *desc;
    }
    if ((cfg.flags & WUI_TK_GPU_FLAG_DISABLE_GPU) != 0u) {
        return NULL;
    }

    wui_tk_gpu_context *ctx = (wui_tk_gpu_context *)calloc(1u, sizeof(*ctx));
    if (!ctx) {
        return NULL;
    }
    ctx->next_serial = 1u;
    ctx->prefer_fewer_images = (cfg.flags & WUI_TK_GPU_FLAG_PREFER_FEWER_IMAGES) != 0u;

    const char *vk_soname = NULL;
    if (cfg.vk_get_instance_proc_addr) {
        memcpy(&ctx->get_instance_proc_addr, &cfg.vk_get_instance_proc_addr,
               sizeof(ctx->get_instance_proc_addr));
    } else {
        ctx->vk_lib = vk_dlopen(&vk_soname);
        if (!ctx->vk_lib) {
            wui_tk_gpu_destroy(ctx);
            return NULL;
        }
        void *sym = vk_dlsym(ctx->vk_lib, "vkGetInstanceProcAddr");
        if (!sym) {
            wui_tk_gpu_destroy(ctx);
            return NULL;
        }
        memcpy(&ctx->get_instance_proc_addr, &sym, sizeof(sym));
    }

    if (cfg.vk_instance) {
        ctx->instance = (VkInstance)cfg.vk_instance;
        ctx->owns_instance = false;
        ctx->has_surface_ext = true;
        if (!load_instance_fns(ctx)) {
            wui_tk_gpu_destroy(ctx);
            return NULL;
        }
    } else {
        if (!load_global_fns(ctx) || !create_owned_instance(ctx, &cfg)) {
            wui_tk_gpu_destroy(ctx);
            return NULL;
        }
    }

    if (cfg.vk_device) {
        if (!adopt_borrowed_device(ctx, &cfg)) {
            wui_tk_gpu_destroy(ctx);
            return NULL;
        }
    } else {
        if (!create_owned_device(ctx, &cfg)) {
            wui_tk_gpu_destroy(ctx);
            return NULL;
        }
    }

    if (ctx->vk_lib) {
        vk_pin_loaded(vk_soname);
    }

    ctx->copy_offset_align = 16u;
    ctx->max_image_dim = UINT32_MAX;
    if (ctx->physical_device) {
        ctx->vk.GetPhysicalDeviceMemoryProperties(ctx->physical_device, &ctx->mem_props);
        VkPhysicalDeviceProperties props;
        ctx->vk.GetPhysicalDeviceProperties(ctx->physical_device, &props);
        ctx->max_image_dim = props.limits.maxImageDimension2D;
        if (props.limits.optimalBufferCopyOffsetAlignment > ctx->copy_offset_align) {
            ctx->copy_offset_align = props.limits.optimalBufferCopyOffsetAlignment;
        }
    }

    if (!create_shared_objects(ctx)) {
        wui_tk_gpu_destroy(ctx);
        return NULL;
    }
    return ctx;
}

void wui_tk_gpu_destroy(wui_tk_gpu_context *ctx) {
    if (!ctx) {
        return;
    }
    if (ctx->device) {
        if (ctx->submitted_serial > 0u && ctx->frame_semaphore) {
            (void)wui_tk_gpu_wait_serial(ctx, ctx->submitted_serial, UINT64_MAX);
        } else if (ctx->vk.DeviceWaitIdle) {
            (void)ctx->vk.DeviceWaitIdle(ctx->device);
        }

        wui_tk_vk_grid_destroy(ctx);
        for (uint32_t i = 0; i < ctx->retiring_count; i++) {
            wui_tk_vk_retired_image *r = &ctx->retiring[i];
            if (!r->external) {
                if (r->view) {
                    ctx->vk.DestroyImageView(ctx->device, r->view, NULL);
                }
                if (r->image) {
                    ctx->vk.DestroyImage(ctx->device, r->image, NULL);
                }
                if (r->memory) {
                    ctx->vk.FreeMemory(ctx->device, r->memory, NULL);
                }
            }
        }
        free(ctx->retiring);

        for (uint32_t i = 0; i < ctx->image_slots_cap; i++) {
            wui_tk_vk_destroy_image_slot(ctx, &ctx->image_slots[i]);
        }
        free(ctx->image_slots);
        wui_tk_slot_pool_destroy(&ctx->image_pool);

        wui_tk_vk_destroy_image_slot(ctx, &ctx->glyph_atlas.img);
        free(ctx->glyph_atlas.pending_buf);
        wui_tk_vk_destroy_image_slot(ctx, &ctx->glyph_atlas_rgba.img);
        free(ctx->glyph_atlas_rgba.pending_buf);
        wui_tk_vk_destroy_image_slot(ctx, &ctx->fallback_white);
        wui_tk_vk_destroy_image_slot(ctx, &ctx->fallback_r8);
        wui_tk_vk_destroy_image_slot(ctx, &ctx->fallback_rgba_zero);

        if (ctx->offscreen.view) {
            ctx->vk.DestroyImageView(ctx->device, ctx->offscreen.view, NULL);
        }
        if (ctx->offscreen.image) {
            ctx->vk.DestroyImage(ctx->device, ctx->offscreen.image, NULL);
        }
        if (ctx->offscreen.memory) {
            ctx->vk.FreeMemory(ctx->device, ctx->offscreen.memory, NULL);
        }
        wui_tk_vk_buffer_destroy(ctx, &ctx->offscreen.readback);

        for (uint32_t i = 0; i < WUI_TK_VK_FRAME_SLOTS; i++) {
            wui_tk_vk_frame_slot *slot = &ctx->slots[i];
            wui_tk_vk_buffer_destroy(ctx, &slot->instances);
            wui_tk_vk_buffer_destroy(ctx, &slot->transforms);
            wui_tk_vk_buffer_destroy(ctx, &slot->clips);
            wui_tk_vk_buffer_destroy(ctx, &slot->staging);
            if (slot->desc_pool) {
                ctx->vk.DestroyDescriptorPool(ctx->device, slot->desc_pool, NULL);
            }
            if (slot->cmd_pool) {
                ctx->vk.DestroyCommandPool(ctx->device, slot->cmd_pool, NULL);
            }
        }

        for (uint32_t i = 0; i < ctx->pipeline_count; i++) {
            if (ctx->pipelines[i].pipeline) {
                ctx->vk.DestroyPipeline(ctx->device, ctx->pipelines[i].pipeline, NULL);
            }
        }
        free(ctx->pipelines);

        if (ctx->pipeline_cache) {
            ctx->vk.DestroyPipelineCache(ctx->device, ctx->pipeline_cache, NULL);
        }
        if (ctx->pipeline_layout) {
            ctx->vk.DestroyPipelineLayout(ctx->device, ctx->pipeline_layout, NULL);
        }
        if (ctx->desc_layout) {
            ctx->vk.DestroyDescriptorSetLayout(ctx->device, ctx->desc_layout, NULL);
        }
        if (ctx->linear_sampler) {
            ctx->vk.DestroySampler(ctx->device, ctx->linear_sampler, NULL);
        }
        if (ctx->frame_semaphore) {
            ctx->vk.DestroySemaphore(ctx->device, ctx->frame_semaphore, NULL);
        }

        if (ctx->owns_device && ctx->vk.DestroyDevice) {
            ctx->vk.DestroyDevice(ctx->device, NULL);
        }
    }

    if (ctx->owns_instance && ctx->instance && ctx->vk.DestroyInstance) {
        ctx->vk.DestroyInstance(ctx->instance, NULL);
    }
    if (ctx->vk_lib) {
        vk_dlclose(ctx->vk_lib);
    }
    free(ctx);
}

wui_tk_gpu_backend_kind wui_tk_gpu_backend(const wui_tk_gpu_context *ctx) {
    return ctx ? WUI_TK_GPU_BACKEND_VULKAN : WUI_TK_GPU_BACKEND_NONE;
}

bool wui_tk_gpu_is_software(const wui_tk_gpu_context *ctx) {
    return ctx ? ctx->is_software : false;
}

wui_tk_str wui_tk_gpu_description(const wui_tk_gpu_context *ctx) {
    return ctx ? wui_tk_cstr(ctx->description) : wui_tk_str_from(NULL, 0);
}

void *wui_tk_gpu_native_device(const wui_tk_gpu_context *ctx) {
    return ctx ? (void *)ctx->device : NULL;
}

bool wui_tk_gpu_get_native_handles(
    const wui_tk_gpu_context *ctx, wui_tk_gpu_native_handles *out) {
    if (!ctx || !out || !ctx->device) {
        if (out) {
            memset(out, 0, sizeof(*out));
        }
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->backend = (uint32_t)WUI_TK_GPU_BACKEND_VULKAN;
    out->graphics_queue_family = ctx->graphics_queue_family;
    out->vk_instance = (void *)ctx->instance;
    out->vk_physical_device = (void *)ctx->physical_device;
    out->vk_device = (void *)ctx->device;
    out->vk_graphics_queue = (void *)ctx->graphics_queue;
    out->vk_get_instance_proc_addr =
        (wui_tk_vk_get_instance_proc_addr_fn)(wui_tk_vk_proc_fn)ctx->get_instance_proc_addr;
    return true;
}

bool wui_tk_gpu_idle(wui_tk_gpu_context *ctx) {
    if (!ctx || !ctx->device) {
        return true;
    }
    if (ctx->submitted_serial > 0u &&
        wui_tk_gpu_completed_serial(ctx) < ctx->submitted_serial) {
        return false;
    }
    wui_tk_gpu_collect_retirements(ctx);
    if (!ctx->glyph_atlas.dirty && ctx->glyph_atlas.pending_buf) {
        free(ctx->glyph_atlas.pending_buf);
        ctx->glyph_atlas.pending_buf = NULL;
        ctx->glyph_atlas.pending_cap = 0u;
        ctx->glyph_atlas.pending_bytes = 0u;
    }
    if (!ctx->glyph_atlas_rgba.dirty && ctx->glyph_atlas_rgba.pending_buf) {
        free(ctx->glyph_atlas_rgba.pending_buf);
        ctx->glyph_atlas_rgba.pending_buf = NULL;
        ctx->glyph_atlas_rgba.pending_cap = 0u;
        ctx->glyph_atlas_rgba.pending_bytes = 0u;
    }
    for (uint32_t i = 0u; i < WUI_TK_VK_FRAME_SLOTS; i++) {
        wui_tk_vk_buffer_destroy(ctx, &ctx->slots[i].staging);
        ctx->slots[i].staging_used = 0u;
    }
    wui_tk_vk_grid_idle(ctx);
#if defined(__GLIBC__) && !defined(WUI_TK_VK_ASAN_ACTIVE)
    (void)malloc_trim(0);
#endif
    return true;
}

uint64_t wui_tk_gpu_submitted_serial(const wui_tk_gpu_context *ctx) {
    return ctx ? ctx->submitted_serial : 0u;
}

uint64_t wui_tk_gpu_completed_serial(const wui_tk_gpu_context *ctx) {
    if (!ctx || !ctx->device || !ctx->frame_semaphore) {
        return 0u;
    }
    uint64_t value = 0u;
    VkResult vr = ctx->vk.GetSemaphoreCounterValue(ctx->device, ctx->frame_semaphore, &value);
    /* A lost device completes no more work, so a caller that only polls must still learn of it. */
    return wui_tk_vk_check((wui_tk_gpu_context *)(void *)ctx, NULL, vr) ? value : 0u;
}

uint64_t wui_tk_gpu_last_gpu_duration_ns(const wui_tk_gpu_context *ctx) {
    (void)ctx;
    return 0u;
}

bool wui_tk_gpu_wait_serial(wui_tk_gpu_context *ctx, uint64_t serial, uint64_t timeout_ns) {
    if (!ctx || !ctx->device || !ctx->frame_semaphore) {
        return false;
    }
    if (serial == 0u) {
        return true;
    }
    uint64_t completed = wui_tk_gpu_completed_serial(ctx);
    if (completed >= serial) {
        return true;
    }
    VkSemaphoreWaitInfo wait = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
        .semaphoreCount = 1u,
        .pSemaphores = &ctx->frame_semaphore,
        .pValues = &serial,
    };
    return wui_tk_vk_check(ctx, NULL, ctx->vk.WaitSemaphores(ctx->device, &wait, timeout_ns));
}

void wui_tk_gpu_collect_retirements(wui_tk_gpu_context *ctx) {
    if (!ctx || ctx->retiring_count == 0u) {
        return;
    }
    uint64_t completed = wui_tk_gpu_completed_serial(ctx);
    uint32_t write_idx = 0u;
    for (uint32_t i = 0; i < ctx->retiring_count; i++) {
        wui_tk_vk_retired_image r = ctx->retiring[i];
        if (r.retire_after_serial <= completed) {
            if (!r.external && ctx->device) {
                if (r.view) {
                    ctx->vk.DestroyImageView(ctx->device, r.view, NULL);
                }
                if (r.image) {
                    ctx->vk.DestroyImage(ctx->device, r.image, NULL);
                }
                if (r.memory) {
                    ctx->vk.FreeMemory(ctx->device, r.memory, NULL);
                }
            }
        } else {
            ctx->retiring[write_idx++] = r;
        }
    }
    ctx->retiring_count = write_idx;
}

size_t wui_tk_gpu_pending_retirement_count(const wui_tk_gpu_context *ctx) {
    return ctx ? (size_t)ctx->retiring_count : 0u;
}

static bool map_image_format(uint32_t format, VkFormat *out_vk, uint32_t *out_bpp) {
    switch ((wui_tk_image_format)format) {
    case WUI_TK_IMAGE_FORMAT_RGBA8:
        *out_vk = VK_FORMAT_R8G8B8A8_UNORM;
        *out_bpp = 4u;
        return true;
    case WUI_TK_IMAGE_FORMAT_BGRA8:
        *out_vk = VK_FORMAT_B8G8R8A8_UNORM;
        *out_bpp = 4u;
        return true;
    case WUI_TK_IMAGE_FORMAT_R8:
        *out_vk = VK_FORMAT_R8_UNORM;
        *out_bpp = 1u;
        return true;
    case WUI_TK_IMAGE_FORMAT_R16F:
        *out_vk = VK_FORMAT_R16_SFLOAT;
        *out_bpp = 2u;
        return true;
    default:
        return false;
    }
}

static bool copy_image_pixels(
    const wui_tk_image_desc *desc, uint32_t bpp, uint8_t **out_copy, size_t *out_bytes) {
    if (bpp == 0u || (size_t)desc->width > SIZE_MAX / (size_t)bpp) {
        return false;
    }
    size_t row_bytes = (size_t)desc->width * (size_t)bpp;
    if (desc->height > 0u && row_bytes > SIZE_MAX / desc->height) {
        return false;
    }
    size_t total = row_bytes * (size_t)desc->height;
    uint8_t *copy = (uint8_t *)calloc(1u, total ? total : 1u);
    if (!copy) {
        return false;
    }
    if (desc->pixels.len > 0u && desc->pixels.data != NULL) {
        size_t src_stride = desc->stride_bytes >= row_bytes ? (size_t)desc->stride_bytes : row_bytes;
        size_t max_rows = desc->pixels.len / row_bytes;
        if (desc->stride_bytes >= row_bytes && desc->stride_bytes > 0u) {
            max_rows = (desc->pixels.len + (src_stride - row_bytes)) / src_stride;
        }
        uint32_t rows = desc->height;
        if ((size_t)rows > max_rows) {
            rows = (uint32_t)max_rows;
        }
        for (uint32_t y = 0; y < rows; y++) {
            size_t src_off = (size_t)y * src_stride;
            if (src_off + row_bytes <= desc->pixels.len) {
                memcpy(copy + (size_t)y * row_bytes, desc->pixels.data + src_off, row_bytes);
            }
        }
    }
    *out_copy = copy;
    *out_bytes = total;
    return true;
}

static bool stage_image_pixels(wui_tk_vk_image_slot *slot, const wui_tk_image_desc *desc, uint32_t bpp) {
    uint8_t *copy = NULL;
    size_t total = 0u;
    if (!copy_image_pixels(desc, bpp, &copy, &total)) {
        return false;
    }
    free(slot->pending_pixels);
    slot->pending_pixels = copy;
    slot->pending_bytes = total;
    slot->needs_upload = true;
    return true;
}

wui_tk_image_handle wui_tk_gpu_create_image(
    wui_tk_gpu_context *ctx, const wui_tk_image_desc *desc) {
    if (!ctx || !desc || desc->width == 0u || desc->height == 0u) {
        return wui_tk_image_handle_nil();
    }
    VkFormat vk_fmt = VK_FORMAT_UNDEFINED;
    uint32_t bpp = 0u;
    if (!map_image_format(desc->format, &vk_fmt, &bpp)) {
        return wui_tk_image_handle_nil();
    }

    wui_tk_image_handle sh = wui_tk_slot_pool_alloc(&ctx->image_pool);
    if (wui_tk_image_handle_is_nil(sh)) {
        return wui_tk_image_handle_nil();
    }
    if (sh.index >= ctx->image_slots_cap) {
        uint32_t old_cap = ctx->image_slots_cap;
        if (!WUI_TK_GROW(ctx->image_slots, ctx->image_slots_cap, sh.index + 1u)) {
            wui_tk_slot_pool_free(&ctx->image_pool, sh);
            return wui_tk_image_handle_nil();
        }
        memset(ctx->image_slots + old_cap, 0,
               (size_t)(ctx->image_slots_cap - old_cap) * sizeof(*ctx->image_slots));
    }

    wui_tk_vk_image_slot *slot = &ctx->image_slots[sh.index];
    if (!wui_tk_vk_create_image_2d(
            ctx, desc->width, desc->height, vk_fmt,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, slot)) {
        wui_tk_slot_pool_free(&ctx->image_pool, sh);
        return wui_tk_image_handle_nil();
    }
    if (!stage_image_pixels(slot, desc, bpp)) {
        wui_tk_vk_destroy_image_slot(ctx, slot);
        wui_tk_slot_pool_free(&ctx->image_pool, sh);
        return wui_tk_image_handle_nil();
    }
    return sh;
}

wui_tk_status wui_tk_gpu_update_image(
    wui_tk_gpu_context *ctx, wui_tk_image_handle handle, const wui_tk_image_desc *desc) {
    if (!ctx || !desc || desc->width == 0u || desc->height == 0u) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    uint32_t idx = wui_tk_slot_pool_lookup(&ctx->image_pool, handle);
    if (idx == 0u || idx >= ctx->image_slots_cap) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    wui_tk_vk_image_slot *slot = &ctx->image_slots[idx];
    if (!slot->live || slot->external) {
        return WUI_TK_ERR_INVALID_ARG;
    }

    VkFormat vk_fmt = VK_FORMAT_UNDEFINED;
    uint32_t bpp = 0u;
    if (!map_image_format(desc->format, &vk_fmt, &bpp)) {
        return WUI_TK_ERR_INVALID_ARG;
    }

    uint8_t *staged = NULL;
    size_t staged_bytes = 0u;
    if (!copy_image_pixels(desc, bpp, &staged, &staged_bytes)) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }

    if (slot->width != desc->width || slot->height != desc->height || slot->format != vk_fmt) {
        wui_tk_vk_image_slot fresh = {0};
        if (!wui_tk_vk_create_image_2d(
                ctx, desc->width, desc->height, vk_fmt,
                VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &fresh)) {
            free(staged);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        if (!wui_tk_vk_retire_image_resources(
                ctx, ctx->submitted_serial, slot->image, slot->memory, slot->view, false)) {
            wui_tk_vk_destroy_image_slot(ctx, &fresh);
            free(staged);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        free(slot->pending_pixels);
        *slot = fresh;
    } else {
        free(slot->pending_pixels);
    }

    slot->pending_pixels = staged;
    slot->pending_bytes = staged_bytes;
    slot->needs_upload = true;
    return WUI_TK_OK;
}

wui_tk_image_handle wui_tk_gpu_backend_register_external(
    wui_tk_gpu_context *ctx, const wui_tk_external_image_desc *desc) {
    if (!ctx || !desc || !desc->view || desc->flags != 0u || desc->reserved != 0u) {
        return wui_tk_image_handle_nil();
    }
    wui_tk_image_handle sh = wui_tk_slot_pool_alloc(&ctx->image_pool);
    if (wui_tk_image_handle_is_nil(sh)) {
        return wui_tk_image_handle_nil();
    }
    if (sh.index >= ctx->image_slots_cap) {
        uint32_t old_cap = ctx->image_slots_cap;
        if (!WUI_TK_GROW(ctx->image_slots, ctx->image_slots_cap, sh.index + 1u)) {
            wui_tk_slot_pool_free(&ctx->image_pool, sh);
            return wui_tk_image_handle_nil();
        }
        memset(ctx->image_slots + old_cap, 0,
               (size_t)(ctx->image_slots_cap - old_cap) * sizeof(*ctx->image_slots));
    }

    wui_tk_vk_image_slot *slot = &ctx->image_slots[sh.index];
    memset(slot, 0, sizeof(*slot));
    slot->image = (VkImage)desc->image;
    slot->view = (VkImageView)desc->view;
    slot->format = (VkFormat)desc->format;
    slot->layout = (VkImageLayout)desc->layout;
    slot->width = desc->width;
    slot->height = desc->height;
    slot->handle_gen = ++ctx->next_handle_gen;
    slot->external = true;
    slot->live = true;
    slot->wait_semaphore = (VkSemaphore)desc->wait;
    slot->wait_semaphore_value = desc->wait_value;
    slot->wait_pending = desc->wait != NULL;
    return sh;
}

void wui_tk_gpu_retire_image(wui_tk_gpu_context *ctx, wui_tk_image_handle handle) {
    if (!ctx || wui_tk_image_handle_is_nil(handle)) {
        return;
    }
    wui_tk_image_handle sh = handle;
    uint32_t idx = wui_tk_slot_pool_lookup(&ctx->image_pool, sh);
    if (idx == 0u || idx >= ctx->image_slots_cap) {
        return;
    }
    wui_tk_vk_image_slot *slot = &ctx->image_slots[idx];
    if (slot->live) {
        if (!slot->external && (slot->image || slot->view || slot->memory)) {
            if (!wui_tk_vk_retire_image_resources(
                    ctx, ctx->submitted_serial, slot->image, slot->memory, slot->view, false)) {
                (void)wui_tk_gpu_wait_serial(ctx, ctx->submitted_serial, UINT64_MAX);
                wui_tk_vk_destroy_image_slot(ctx, slot);
            } else {
                slot->image = VK_NULL_HANDLE;
                slot->view = VK_NULL_HANDLE;
                slot->memory = VK_NULL_HANDLE;
            }
        }
        free(slot->pending_pixels);
        memset(slot, 0, sizeof(*slot));
    }
    (void)wui_tk_slot_pool_free(&ctx->image_pool, sh);
}

bool wui_tk_gpu_is_image_valid(const wui_tk_gpu_context *ctx, wui_tk_image_handle handle) {
    if (!ctx || wui_tk_image_handle_is_nil(handle)) {
        return false;
    }
    uint32_t idx = wui_tk_slot_pool_lookup(&ctx->image_pool, handle);
    return idx > 0u && idx < ctx->image_slots_cap && ctx->image_slots[idx].live;
}

static VkFormat atlas_vk_format(uint32_t format, uint32_t *out_bpp) {
    if (format == WUI_TK_GLYPH_ATLAS_RGBA8) {
        *out_bpp = 4u;
        return VK_FORMAT_R8G8B8A8_UNORM;
    }
    if (format == WUI_TK_GLYPH_ATLAS_BGRA8) {
        *out_bpp = 4u;
        return VK_FORMAT_B8G8R8A8_UNORM;
    }
    *out_bpp = 1u;
    return VK_FORMAT_R8_UNORM;
}

static wui_tk_rect2i clamp_atlas_rect(wui_tk_rect2i r, uint32_t width, uint32_t height) {
    if (r.width <= 0 || r.height <= 0 || width == 0u || height == 0u) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    int64_t x0 = r.x;
    int64_t y0 = r.y;
    int64_t x1 = (int64_t)r.x + (int64_t)r.width;
    int64_t y1 = (int64_t)r.y + (int64_t)r.height;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int64_t)width) x1 = (int64_t)width;
    if (y1 > (int64_t)height) y1 = (int64_t)height;
    if (x1 <= x0 || y1 <= y0) {
        return wui_tk_rect2i_make(0, 0, 0, 0);
    }
    return wui_tk_rect2i_make((int32_t)x0, (int32_t)y0, (int32_t)(x1 - x0), (int32_t)(y1 - y0));
}

static wui_tk_status stage_atlas_plane(
    wui_tk_vk_atlas_plane *plane,
    uint32_t width, uint32_t height, uint32_t format, uint32_t stride_bytes,
    wui_tk_bytes pixels, uint64_t upload_serial,
    bool has_dirty, wui_tk_rect2i dirty_rect, uint32_t dirty_flags, uint64_t base_serial) {
    if (pixels.len == 0u || !pixels.data) {
        return WUI_TK_OK;
    }
    uint32_t bpp = 1u;
    VkFormat vk_fmt = atlas_vk_format(format, &bpp);
    bool has_live_img = (plane->img.image != VK_NULL_HANDLE && !plane->retire_pending);
    if ((has_live_img || plane->dirty) &&
        plane->serial == upload_serial &&
        plane->req_w == width &&
        plane->req_h == height &&
        plane->req_fmt == format) {
        return WUI_TK_OK;
    }

    size_t full_row_bytes = (size_t)width * (size_t)bpp;
    if (height > 0u && full_row_bytes > SIZE_MAX / (size_t)height) {
        return WUI_TK_ERR_OVERFLOW;
    }

    wui_tk_rect2i full_rect = wui_tk_rect2i_make(0, 0, (int32_t)width, (int32_t)height);
    wui_tk_rect2i clamped = has_dirty ? clamp_atlas_rect(dirty_rect, width, height)
                                      : wui_tk_rect2i_make(0, 0, 0, 0);
    bool rect_valid = has_dirty &&
                      (dirty_flags & WUI_TK_ATLAS_DIRTY_FULL) == 0u &&
                      clamped.width > 0 && clamped.height > 0;
    bool existing_matches = has_live_img &&
                            plane->img.width == width &&
                            plane->img.height == height &&
                            plane->img.format == vk_fmt;
    bool can_merge_pending = plane->dirty &&
                             plane->req_w == width &&
                             plane->req_h == height &&
                             plane->req_fmt == format;
    bool serial_contiguous = (base_serial == 0u || plane->serial >= base_serial);

    wui_tk_rect2i upload_rect = full_rect;
    bool is_full = true;
    bool needs_clear = false;

    if (can_merge_pending) {
        if (!plane->pending_full && rect_valid && serial_contiguous) {
            wui_tk_rect2i merged = wui_tk_rect2i_union(plane->pending_rect, clamped);
            if (plane->needs_clear) {
                uint64_t merged_area = (uint64_t)merged.width * (uint64_t)merged.height;
                uint64_t full_area = (uint64_t)width * (uint64_t)height;
                if (merged_area * 2u < full_area) {
                    upload_rect = merged;
                    is_full = false;
                    needs_clear = true;
                }
            } else {
                upload_rect = merged;
                is_full = false;
                needs_clear = false;
            }
        }
    } else if (existing_matches) {
        if (rect_valid && serial_contiguous) {
            upload_rect = clamped;
            is_full = false;
            needs_clear = false;
        }
    } else if (!has_live_img) {
        if (rect_valid && base_serial == 0u) {
            uint64_t rect_area = (uint64_t)clamped.width * (uint64_t)clamped.height;
            uint64_t full_area = (uint64_t)width * (uint64_t)height;
            if (rect_area * 2u < full_area) {
                upload_rect = clamped;
                is_full = false;
                needs_clear = true;
            }
        }
    }

    size_t copy_row_bytes = (size_t)upload_rect.width * (size_t)bpp;
    size_t total = copy_row_bytes * (size_t)upload_rect.height;
    if (total > plane->pending_cap) {
        uint8_t *next = (uint8_t *)realloc(plane->pending_buf, total);
        if (!next) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        plane->pending_buf = next;
        plane->pending_cap = total;
    }

    size_t src_stride = stride_bytes >= full_row_bytes ? (size_t)stride_bytes : full_row_bytes;
    size_t x_byte_off = (size_t)upload_rect.x * (size_t)bpp;
    for (int32_t row = 0; row < upload_rect.height; row++) {
        size_t src_off = (size_t)(upload_rect.y + row) * src_stride + x_byte_off;
        uint8_t *dst_row = plane->pending_buf + (size_t)row * copy_row_bytes;
        if (src_off + copy_row_bytes <= pixels.len) {
            memcpy(dst_row, pixels.data + src_off, copy_row_bytes);
        } else if (src_off < pixels.len) {
            size_t avail = pixels.len - src_off;
            memcpy(dst_row, pixels.data + src_off, avail);
            memset(dst_row + avail, 0, copy_row_bytes - avail);
        } else {
            memset(dst_row, 0, copy_row_bytes);
        }
    }

    plane->pending_bytes = total;
    plane->pending_rect = upload_rect;
    plane->pending_full = is_full;
    plane->needs_clear = needs_clear;
    plane->req_w = width;
    plane->req_h = height;
    plane->req_fmt = format;
    plane->serial = upload_serial;
    plane->dirty = true;
    return WUI_TK_OK;
}

wui_tk_status wui_tk_gpu_sync_glyph_atlas_dirty(
    wui_tk_gpu_context *ctx,
    const wui_tk_glyph_atlas_view *atlas,
    const wui_tk_gpu_atlas_dirty *dirty) {
    if (!ctx) {
        return WUI_TK_ERR_INVALID_ARG;
    }
    if (!atlas || atlas->width == 0u || atlas->height == 0u) {
        return WUI_TK_OK;
    }

    bool has_dirty = (dirty != NULL);
    wui_tk_status st = stage_atlas_plane(
        &ctx->glyph_atlas,
        atlas->width, atlas->height, atlas->format, atlas->stride_bytes,
        atlas->pixels, atlas->upload_serial,
        has_dirty,
        has_dirty ? dirty->r8_rect : wui_tk_rect2i_make(0, 0, 0, 0),
        has_dirty ? dirty->r8_flags : (uint32_t)WUI_TK_ATLAS_DIRTY_FULL,
        has_dirty ? dirty->r8_base_serial : 0u);
    if (st != WUI_TK_OK) {
        return st;
    }

    uint64_t rgba_serial = has_dirty ? dirty->rgba8_serial : atlas->upload_serial;
    if (atlas->rgba8_pixels.len > 0u && atlas->rgba8_pixels.data) {
        uint32_t rgba_fmt = atlas->rgba8_format != 0u
            ? atlas->rgba8_format
            : (uint32_t)WUI_TK_GLYPH_ATLAS_RGBA8;
        st = stage_atlas_plane(
            &ctx->glyph_atlas_rgba,
            atlas->width, atlas->height, rgba_fmt, atlas->rgba8_stride_bytes,
            atlas->rgba8_pixels, rgba_serial,
            has_dirty,
            has_dirty ? dirty->rgba8_rect : wui_tk_rect2i_make(0, 0, 0, 0),
            has_dirty ? dirty->rgba8_flags : (uint32_t)WUI_TK_ATLAS_DIRTY_FULL,
            has_dirty ? dirty->rgba8_base_serial : 0u);
    } else if (atlas->format != WUI_TK_GLYPH_ATLAS_R8 &&
               atlas->pixels.len > 0u && atlas->pixels.data) {
        st = stage_atlas_plane(
            &ctx->glyph_atlas_rgba,
            atlas->width, atlas->height, atlas->format, atlas->stride_bytes,
            atlas->pixels, rgba_serial,
            has_dirty,
            has_dirty ? dirty->rgba8_rect : wui_tk_rect2i_make(0, 0, 0, 0),
            has_dirty ? dirty->rgba8_flags : (uint32_t)WUI_TK_ATLAS_DIRTY_FULL,
            has_dirty ? dirty->rgba8_base_serial : 0u);
    } else {
        /* Drop any prior RGBA8 atlas when the font system resets back to R8-only storage. */
        if (ctx->glyph_atlas_rgba.img.image != VK_NULL_HANDLE) {
            ctx->glyph_atlas_rgba.retire_pending = true;
        }
        ctx->glyph_atlas_rgba.dirty = false;
        ctx->glyph_atlas_rgba.pending_bytes = 0u;
        ctx->glyph_atlas_rgba.serial = 0u;
    }
    return st;
}

wui_tk_status wui_tk_gpu_sync_glyph_atlas(
    wui_tk_gpu_context *ctx, const wui_tk_glyph_atlas_view *atlas) {
    return wui_tk_gpu_sync_glyph_atlas_dirty(ctx, atlas, NULL);
}

void wui_tk_gpu_set_image_resolver(
    wui_tk_gpu_context *ctx, wui_tk_gpu_image_resolve_fn fn, void *user) {
    if (!ctx) {
        return;
    }
    ctx->image_resolve_fn = fn;
    ctx->image_resolve_user = user;
}

void wui_tk_gpu_set_font_session(
    wui_tk_gpu_context *ctx, wui_tk_font_session *fonts) {
    if (!ctx) {
        return;
    }
    ctx->fonts = fonts;
}
