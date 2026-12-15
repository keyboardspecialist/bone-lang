#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L

#include "bone/package.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static char directory[] = "/tmp/bone-package-fuzz-XXXXXX";
static char source_path[sizeof(directory) + 12];

static void cleanup(void) {
    if (source_path[0] != '\0') (void)unlink(source_path);
    if (directory[0] != '\0') (void)rmdir(directory);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    static bool initialized;
    if (size > 262144) return 0;
    if (!initialized) {
        if (mkdtemp(directory) == NULL) return 0;
        (void)snprintf(source_path, sizeof(source_path), "%s/input.bone", directory);
        if (atexit(cleanup) != 0) {
            cleanup();
            return 0;
        }
        initialized = true;
    }
    FILE *stream = fopen(source_path, "wb");
    if (stream == NULL) return 0;
    bool written = fwrite(data, 1, size, stream) == size;
    if (fclose(stream) != 0) written = false;
    if (!written) {
        (void)unlink(source_path);
        return 0;
    }
    BonePackage package;
    BoneDiagnostics diagnostics;
    char error[256];
    bone_package_init(&package);
    bone_diagnostics_init(&diagnostics);
    (void)bone_package_load_directory(
        &package, directory, &diagnostics, error, sizeof(error));
    bone_diagnostics_free(&diagnostics);
    bone_package_free(&package);
    (void)unlink(source_path);
    return 0;
}
