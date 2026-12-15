/* dladdr and Dl_info are extensions beyond POSIX. */
#define _GNU_SOURCE
#define _DARWIN_C_SOURCE

#include "wasm_emit_loader.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef bool (*EmitFunction)(const BoneWasmEmitRequest *, BoneWasmModule *, BoneDiagnostics *);

static EmitFunction emit_function;
/* An object in this executable, to find the directory it was loaded from. */
static const char anchor = 0;

bool bone_wasm_emitter_load(void) {
    if (emit_function != NULL) return true;
    Dl_info info;
    if (dladdr(&anchor, &info) == 0 || info.dli_fname == NULL) {
        fputs("bone: cannot find the directory of the bone executable\n", stderr);
        return false;
    }
    const char *slash = strrchr(info.dli_fname, '/');
    size_t directory = slash == NULL ? 0 : (size_t)(slash - info.dli_fname) + 1;
    size_t length = directory + strlen(BONE_WASM_EMIT_MODULE) + 1;
    char *path = malloc(length);
    if (path == NULL) {
        fputs("bone: compilation stopped because the compiler ran out of memory\n", stderr);
        return false;
    }
    memcpy(path, info.dli_fname, directory);
    memcpy(path + directory, BONE_WASM_EMIT_MODULE, length - directory);
    void *handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (handle != NULL) {
        /* POSIX's sanctioned way to turn dlsym's result into a function pointer. */
        *(void **)&emit_function = dlsym(handle, "bone_wasm_emit");
    }
    if (handle == NULL || emit_function == NULL) {
        const char *reason = dlerror();
        fprintf(stderr, "bone: cannot load the Wasm emitter %s: %s\n", path,
            reason != NULL ? reason : "it lacks the emitter");
        emit_function = NULL;
        free(path);
        return false;
    }
    free(path);
    return true;
}

bool bone_wasm_emitter_emit(const BoneWasmEmitRequest *request, BoneWasmModule *module,
    BoneDiagnostics *diagnostics) {
    return emit_function(request, module, diagnostics);
}
