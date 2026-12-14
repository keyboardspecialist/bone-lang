/* dladdr and Dl_info are extensions beyond POSIX. */
#define _GNU_SOURCE
#define _DARWIN_C_SOURCE

#include "wasm_emit_loader.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef bool (*EmitFunction)(const SolWasmEmitRequest *, SolWasmModule *, SolDiagnostics *);
typedef void (*FreeFunction)(SolWasmModule *);

static EmitFunction emit_function;
static FreeFunction free_function;
/* An object in this executable, to find the directory it was loaded from. */
static const char anchor = 0;

bool sol_wasm_emitter_load(void) {
    if (emit_function != NULL) return true;
    Dl_info info;
    if (dladdr(&anchor, &info) == 0 || info.dli_fname == NULL) {
        fputs("sol: cannot find the directory of the sol executable\n", stderr);
        return false;
    }
    const char *slash = strrchr(info.dli_fname, '/');
    size_t directory = slash == NULL ? 0 : (size_t)(slash - info.dli_fname) + 1;
    size_t length = directory + strlen(SOL_WASM_EMIT_MODULE) + 1;
    char *path = malloc(length);
    if (path == NULL) {
        fputs("sol: compilation stopped because the compiler ran out of memory\n", stderr);
        return false;
    }
    memcpy(path, info.dli_fname, directory);
    memcpy(path + directory, SOL_WASM_EMIT_MODULE, length - directory);
    void *handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (handle != NULL) {
        /* POSIX's sanctioned way to turn dlsym's result into a function pointer. */
        *(void **)&emit_function = dlsym(handle, "sol_wasm_emit");
        *(void **)&free_function = dlsym(handle, "sol_wasm_module_free");
    }
    if (handle == NULL || emit_function == NULL || free_function == NULL) {
        const char *reason = dlerror();
        fprintf(stderr, "sol: cannot load the Wasm emitter %s: %s\n", path,
            reason != NULL ? reason : "it lacks the emitter's functions");
        emit_function = NULL;
        free_function = NULL;
        free(path);
        return false;
    }
    free(path);
    return true;
}

bool sol_wasm_emitter_emit(const SolWasmEmitRequest *request, SolWasmModule *module,
    SolDiagnostics *diagnostics) {
    return emit_function(request, module, diagnostics);
}

void sol_wasm_emitter_module_free(SolWasmModule *module) {
    if (free_function != NULL) free_function(module);
}
