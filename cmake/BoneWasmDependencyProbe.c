#include <wasm.h>

#include <stdint.h>
#include <stdlib.h>

/* A module exporting `probe`, a function of no parameters returning the i32 4. */
static const uint8_t probe_module[] = {
    0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
    /* type section: one type, () -> i32 */
    0x01, 0x05, 0x01, 0x60, 0x00, 0x01, 0x7f,
    /* function section: one function of type 0 */
    0x03, 0x02, 0x01, 0x00,
    /* export section: "probe", function 0 */
    0x07, 0x09, 0x01, 0x05, 'p', 'r', 'o', 'b', 'e', 0x00, 0x00,
    /* code section: no locals, i32.const 4, end */
    0x0a, 0x06, 0x01, 0x04, 0x00, 0x41, 0x04, 0x0b,
};

int main(void) {
    wasm_engine_t *engine = wasm_engine_new();
    wasm_store_t *store = engine == NULL ? NULL : wasm_store_new(engine);
    wasm_byte_vec_t bytes = {sizeof(probe_module), (wasm_byte_t *)probe_module};
    if (store == NULL || !wasm_module_validate(store, &bytes)) {
        if (store != NULL) wasm_store_delete(store);
        if (engine != NULL) wasm_engine_delete(engine);
        return 14;
    }
    wasm_module_t *compiled = wasm_module_new(store, &bytes);
    if (compiled == NULL) {
        wasm_store_delete(store); wasm_engine_delete(engine);
        return 15;
    }
    wasm_extern_vec_t imports = WASM_EMPTY_VEC;
    wasm_trap_t *trap = NULL;
    wasm_instance_t *instance = wasm_instance_new(store, compiled, &imports, &trap);
    if (instance == NULL || trap != NULL) {
        if (trap != NULL) wasm_trap_delete(trap);
        wasm_module_delete(compiled); wasm_store_delete(store); wasm_engine_delete(engine);
        return 16;
    }
    wasm_extern_vec_t exports;
    wasm_instance_exports(instance, &exports);
    int result = 17;
    if (exports.size == 1 && wasm_extern_kind(exports.data[0]) == WASM_EXTERN_FUNC) {
        wasm_val_t value[1];
        wasm_val_vec_t args = WASM_EMPTY_VEC;
        wasm_val_vec_t values = WASM_ARRAY_VEC(value);
        trap = wasm_func_call(wasm_extern_as_func(exports.data[0]), &args, &values);
        if (trap == NULL && value[0].kind == WASM_I32 && value[0].of.i32 == 4) result = 0;
        if (trap != NULL) wasm_trap_delete(trap);
    }
    wasm_extern_vec_delete(&exports);
    wasm_instance_delete(instance); wasm_module_delete(compiled);
    wasm_store_delete(store); wasm_engine_delete(engine);
    return result;
}
