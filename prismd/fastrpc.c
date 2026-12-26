#include "prism.h"
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

/* Public FastRPC remote.h ABI. Bionic vendor libraries are loaded only on Android. */
#ifdef __ANDROID__
typedef union { struct { void *pv; size_t nLen; } buf; uint64_t h64; } remote_arg;
struct remote_rpc_control_unsigned_module { int domain, enable; };
#define DSPRPC_CONTROL_UNSIGNED_MODULE 2
#define CDSP_DOMAIN_ID 3
#else
#include <fastrpc/remote.h>
#endif
_Static_assert(sizeof(remote_arg)==16, "arm64 ABI");
static uint64_t handle;
struct RpcApi {
    int (*control)(uint32_t, void *, uint32_t);
    int (*open)(const char *, uint64_t *);
    int (*invoke)(uint64_t, uint32_t, remote_arg *);
    int (*close)(uint64_t);
};
static struct RpcApi rpc;

typedef void *(*LoadLibrary)(const char *, int);

/* Select a complete API from one DSO. The successful DSO stays loaded for
 * this single-session helper's lifetime (FastRPC may keep listener threads). */
static int load_api(LoadLibrary load, const char *name, const char *route) {
    dlerror();
    void *lib = load(name, RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        const char *why = dlerror();
        fprintf(stderr, "prismd: %s %s: %s\n", route, name,
                why ? why : "not available (see linker log)");
        return -1;
    }
    struct RpcApi candidate = {
        .control = dlsym(lib, "remote_session_control"),
        .open = dlsym(lib, "remote_handle64_open"),
        .invoke = dlsym(lib, "remote_handle64_invoke"),
        .close = dlsym(lib, "remote_handle64_close"),
    };
    if (!candidate.control || !candidate.open || !candidate.invoke || !candidate.close) {
        fprintf(stderr, "prismd: %s %s: incomplete FastRPC API\n", route, name);
        dlclose(lib);
        return -1;
    }
    rpc = candidate;
    fprintf(stderr, "prismd: FastRPC %s via %s\n", name, route);
    return 0;
}

static int load_rpc(void) {
#ifdef __ANDROID__
    /* Absolute /vendor paths are not generally in the default namespace.
     * Ask the platform to resolve SONAMEs. libvndksupport is optional, not
     * part of the NDK; only use namespaces exported by the system. */
    if (!load_api(dlopen, "libcdsprpc.so", "default")) return 0;
    void *vndk = dlopen("libvndksupport.so", RTLD_NOW | RTLD_LOCAL);
    LoadLibrary vendor = vndk ? dlsym(vndk, "android_load_sphal_library") : NULL;
    if (!vendor) fprintf(stderr, "prismd: platform SP-HAL loader unavailable\n");
    if (vendor && !load_api(vendor, "libcdsprpc.so", "SP-HAL")) return 0;
    /* Some devices expose the multi-domain API under the legacy SONAME.
     * Both the session control and the URI below still explicitly select CDSP. */
    if (!load_api(dlopen, "libadsprpc.so", "default")) return 0;
    if (vendor && !load_api(vendor, "libadsprpc.so", "SP-HAL")) return 0;
    return -1;
#else
    return load_api(dlopen, "libcdsprpc.so.1", "linux");
#endif
}

int backend_open(void) {
    if (load_rpc()) return -1;
    /* Never change loaders or domains on a real PD, open or invoke error. */
    struct remote_rpc_control_unsigned_module pd = { CDSP_DOMAIN_ID, 1 };
    int rc = rpc.control(DSPRPC_CONTROL_UNSIGNED_MODULE, &pd, sizeof(pd));
    if (rc) { fprintf(stderr, "prismd: CDSP user PD rc=%#x\n", rc); return rc; }
    rc = rpc.open("file:///libprism_skel.so?prism_skel_handle_invoke&_modver=1.0&_dom=cdsp", &handle);
    if (rc) fprintf(stderr, "prismd: CDSP skel open rc=%#x\n", rc);
    return rc;
}

int backend_flow(Request *r, uint8_t *cur, uint8_t *prev, uint8_t *out) {
    remote_arg a[] = { {.buf={r,sizeof(*r)}}, {.buf={cur,plane(r)}},
                       {.buf={prev,plane(r)}}, {.buf={out,5 * blocks(r)}} };
    int rc = rpc.invoke(handle, 0x02030100, a);
    if (rc) fprintf(stderr, "prismd: CDSP invoke rc=%#x\n", rc);
    return rc;
}

void backend_close(void) { rpc.close(handle); }
