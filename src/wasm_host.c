#define _POSIX_C_SOURCE 200809L

#include "wasm_host.h"

#include <wasm.h>
#include <wasmtime.h>

#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Native stack kept free below the deepest Wasm frame for host functions. */
#define HOST_STACK_HEADROOM ((size_t)4 * 1024 * 1024)
#define STACK_GRANULARITY ((size_t)1024 * 1024)
#define WASM_PAGE ((uint64_t)65536)
/* Far more than placing a module's data takes, and an end to the start
   function of a module the compiler did not write. */
#define INSTANTIATION_FUEL UINT64_C(10000000000)

typedef struct BoneWasmHostInstance Run;

typedef struct {
    Run *run;
    const BoneWasmHostImport *import;
} ImportBinding;

/* A compiled, instantiated module; request and outcome belong to the current call. */
struct BoneWasmHostInstance {
    const BoneWasmHostRequest *request;
    BoneWasmHostOutcome *outcome;
    wasm_engine_t *engine;
    wasmtime_store_t *store;
    wasmtime_linker_t *linker;
    wasmtime_module_t *module;
    wasmtime_instance_t instance;
    bool instantiated;
    /* Fixed by the engine configuration and the linker. */
    size_t stack_bytes;
    bool metered;
    size_t import_count;
    wasmtime_context_t *context;
    wasmtime_memory_t memory;
    wasmtime_func_t alloc;
    ImportBinding *bindings;
    /* Set by bone_wasm_host_fail during a host function. */
    bool host_failed;
    /* The fuel ran out while a host function allocated. */
    bool out_of_fuel;
    /* The thread the module runs on, and the function it is to run there,
       NULL once it has; closing ends it. */
    pthread_t thread;
    pthread_mutex_t mutex;
    pthread_cond_t changed;
    void (*job)(Run *run);
    bool closing;
    bool threaded;
};

struct BoneWasmHostCall {
    Run *run;
};

static void set_error(BoneWasmHostOutcome *outcome, const char *format, ...) {
    outcome->status = BONE_WASM_HOST_ERROR;
    va_list arguments;
    va_start(arguments, format);
    (void)vsnprintf(outcome->error, sizeof(outcome->error), format, arguments);
    va_end(arguments);
}

/* Consumes the error or trap and records its message. */
static void set_engine_error(BoneWasmHostOutcome *outcome, const char *what,
    wasmtime_error_t *error, wasm_trap_t *trap) {
    wasm_byte_vec_t message = WASM_EMPTY_VEC;
    if (error != NULL) wasmtime_error_message(error, &message);
    else if (trap != NULL) wasm_trap_message(trap, &message);
    /* Engine messages span several lines; keep the start, on one line. */
    char text[200];
    size_t length = 0;
    for (size_t index = 0; index < message.size && length + 1 < sizeof(text); ++index) {
        char byte = message.data[index];
        if (byte == '\0') break;
        if (byte == '\n' || byte == '\r' || byte == '\t') byte = ' ';
        if (byte == ' ' && length != 0 && text[length - 1] == ' ') continue;
        text[length++] = byte;
    }
    text[length] = '\0';
    set_error(outcome, "%s: %s", what, text);
    wasm_byte_vec_delete(&message);
    if (error != NULL) wasmtime_error_delete(error);
    if (trap != NULL) wasm_trap_delete(trap);
}

static bool set_failure_message(BoneWasmHostOutcome *outcome, const char *bytes,
    size_t length) {
    free(outcome->failure_message);
    outcome->failure_message = malloc(length == 0 ? 1 : length);
    outcome->failure_message_length = 0;
    if (outcome->failure_message == NULL) return false;
    if (length != 0) memcpy(outcome->failure_message, bytes, length);
    outcome->failure_message_length = length;
    return true;
}

bool bone_wasm_host_memory(BoneWasmHostCall *call, uint8_t **data, size_t *size) {
    if (call == NULL || data == NULL || size == NULL) return false;
    *data = wasmtime_memory_data(call->run->context, &call->run->memory);
    *size = wasmtime_memory_data_size(call->run->context, &call->run->memory);
    return *data != NULL;
}

static bool ran_out_of_fuel(const wasm_trap_t *trap) {
    wasmtime_trap_code_t code;
    return trap != NULL && wasmtime_trap_code(trap, &code)
        && code == WASMTIME_TRAP_CODE_OUT_OF_FUEL;
}

bool bone_wasm_host_alloc(BoneWasmHostCall *call, size_t size, int64_t *address) {
    if (call == NULL || address == NULL || size > (size_t)INT64_MAX) return false;
    wasmtime_val_t argument = {.kind = WASMTIME_I64, .of.i64 = (int64_t)size};
    wasmtime_val_t result;
    wasm_trap_t *trap = NULL;
    wasmtime_error_t *error = wasmtime_func_call(call->run->context, &call->run->alloc,
        &argument, 1, &result, 1, &trap);
    if (error != NULL || trap != NULL) {
        /* An allocation failure has already been published by the module. */
        call->run->out_of_fuel = ran_out_of_fuel(trap);
        if (error != NULL) wasmtime_error_delete(error);
        if (trap != NULL) wasm_trap_delete(trap);
        return false;
    }
    *address = result.of.i64;
    return true;
}

bool bone_wasm_host_set_fuel(BoneWasmHostCall *call, uint64_t fuel, uint64_t *was) {
    wasmtime_error_t *error = wasmtime_context_get_fuel(call->run->context, was);
    if (error == NULL) error = wasmtime_context_set_fuel(call->run->context, fuel);
    if (error != NULL) wasmtime_error_delete(error);
    return error == NULL;
}

void bone_wasm_host_fail(BoneWasmHostCall *call, int32_t code,
    const char *message, size_t length) {
    if (call == NULL) return;
    BoneWasmHostOutcome *outcome = call->run->outcome;
    call->run->host_failed = true;
    outcome->failure_code = code;
    if (message != NULL) (void)set_failure_message(outcome, message, length);
}

static wasm_trap_t *import_callback(void *env, wasmtime_caller_t *caller,
    const wasmtime_val_t *arguments, size_t argument_count,
    wasmtime_val_t *results, size_t result_count) {
    (void)caller;
    ImportBinding *binding = env;
    static const char message[] = "bone host function failed";
    int64_t small[8] = {0};
    int64_t *values = argument_count <= 8 ? small
        : malloc(argument_count * sizeof(*values));
    if (values == NULL || result_count != 1) {
        if (values != small) free(values);
        return wasmtime_trap_new(message, sizeof(message) - 1);
    }
    for (size_t index = 0; index < argument_count; ++index) {
        values[index] = arguments[index].of.i64;
    }
    BoneWasmHostCall call = {.run = binding->run};
    int64_t result = 0;
    bool succeeded = binding->import->function(binding->import->context, &call,
        values, argument_count, &result);
    if (values != small) free(values);
    if (!succeeded) return wasmtime_trap_new(message, sizeof(message) - 1);
    results[0].kind = WASMTIME_I64;
    results[0].of.i64 = result;
    return NULL;
}

static bool define_imports(Run *run, wasmtime_linker_t *linker) {
    const BoneWasmHostRequest *request = run->request;
    for (size_t index = 0; index < request->import_count; ++index) {
        const BoneWasmHostImport *import = &request->imports[index];
        wasm_valtype_vec_t parameters;
        wasm_valtype_vec_t results;
        wasm_valtype_vec_new_uninitialized(&parameters, import->parameter_count);
        wasm_valtype_vec_new_uninitialized(&results, 1);
        for (size_t parameter = 0; parameter < import->parameter_count; ++parameter) {
            parameters.data[parameter] = wasm_valtype_new(WASM_I64);
        }
        results.data[0] = wasm_valtype_new(WASM_I64);
        wasm_functype_t *type = wasm_functype_new(&parameters, &results);
        run->bindings[index] = (ImportBinding){.run = run, .import = import};
        wasmtime_error_t *error = wasmtime_linker_define_func(linker,
            BONE_WASM_IMPORT_MODULE, strlen(BONE_WASM_IMPORT_MODULE),
            import->name, strlen(import->name), type, import_callback,
            &run->bindings[index], NULL);
        wasm_functype_delete(type);
        if (error != NULL) {
            set_engine_error(run->outcome, "cannot define host function", error, NULL);
            return false;
        }
    }
    return true;
}

static bool read_global(Run *run, const wasmtime_instance_t *instance,
    const char *name, wasmtime_val_t *value) {
    wasmtime_extern_t item;
    if (!wasmtime_instance_export_get(run->context, instance, name, strlen(name), &item)
        || item.kind != WASMTIME_EXTERN_GLOBAL) return false;
    wasmtime_global_get(run->context, &item.of.global, value);
    return true;
}

/*
 * After the entry call was cut short: a failure published by the module or by
 * a host function becomes BONE_WASM_HOST_FAILED, running out of fuel is its own
 * status, and anything else is an engine error. The engine reports a failing
 * host function as an error and a Wasm trap as a trap; exactly one is set.
 */
static void read_failure(Run *run, const wasmtime_instance_t *instance,
    wasmtime_error_t *error, wasm_trap_t *trap) {
    BoneWasmHostOutcome *outcome = run->outcome;
    /* First, since the globals may still hold the last call's failure. */
    if (run->out_of_fuel || ran_out_of_fuel(trap)) {
        if (error != NULL) wasmtime_error_delete(error);
        if (trap != NULL) wasm_trap_delete(trap);
        outcome->status = BONE_WASM_HOST_OUT_OF_FUEL;
        return;
    }
    wasmtime_val_t code;
    wasmtime_val_t start;
    wasmtime_val_t end;
    wasmtime_val_t message;
    if (!read_global(run, instance, BONE_WASM_EXPORT_FAILURE_CODE, &code)
        || !read_global(run, instance, BONE_WASM_EXPORT_FAILURE_SPAN_START, &start)
        || !read_global(run, instance, BONE_WASM_EXPORT_FAILURE_SPAN_END, &end)
        || !read_global(run, instance, BONE_WASM_EXPORT_FAILURE_MESSAGE, &message)) {
        set_engine_error(outcome, "module does not export the Bone failure globals",
            error, trap);
        return;
    }
    if (code.of.i32 == 0 && !run->host_failed) {
        set_engine_error(outcome, "the entry stopped without a Bone failure", error, trap);
        return;
    }
    if (error != NULL) wasmtime_error_delete(error);
    if (trap != NULL) wasm_trap_delete(trap);
    outcome->status = BONE_WASM_HOST_FAILED;
    outcome->failure_span_start = (size_t)(uint32_t)start.of.i32;
    outcome->failure_span_end = (size_t)(uint32_t)end.of.i32;
    /* A host failure keeps the code and text the host function supplied. */
    if (code.of.i32 == 0) return;
    outcome->failure_code = code.of.i32;
    uint64_t address = (uint64_t)message.of.i64;
    if (address == 0) return;
    const uint8_t *data = wasmtime_memory_data(run->context, &run->memory);
    size_t size = wasmtime_memory_data_size(run->context, &run->memory);
    uint64_t length = 0;
    if (data == NULL || address > size || size - address < 8) {
        set_error(outcome, "Bone failure message lies outside guest memory");
        return;
    }
    for (size_t byte = 0; byte < 8; ++byte) {
        length |= (uint64_t)data[address + byte] << (8 * byte);
    }
    if (length > size - address - 8) {
        set_error(outcome, "Bone failure message lies outside guest memory");
    } else if (!set_failure_message(outcome, (const char *)data + address + 8,
            (size_t)length)) {
        set_error(outcome, "out of memory");
    }
}

static bool request_valid(const BoneWasmHostRequest *request, BoneWasmHostOutcome *outcome);

/* The engine a request's module runs on; NULL when there is none. */
static wasm_engine_t *new_engine(const BoneWasmHostRequest *request) {
    wasm_config_t *config = wasm_config_new();
    if (config == NULL) return NULL;
    /* The engine insists that its (unused) async stacks could hold the Wasm stack. */
    wasmtime_config_async_stack_size_set(config, request->stack_bytes + STACK_GRANULARITY);
    wasmtime_config_max_wasm_stack_set(config, request->stack_bytes);
    wasmtime_config_consume_fuel_set(config, request->fuel != 0);
    /* Module interface version 3: the WebAssembly 2.0 features, tail calls and
       exception handling. Sign-extension and non-trapping float-to-int
       conversions have no switch; they are always on. */
    wasmtime_config_wasm_bulk_memory_set(config, true);
    wasmtime_config_wasm_multi_value_set(config, true);
    wasmtime_config_wasm_reference_types_set(config, true);
    wasmtime_config_wasm_simd_set(config, true);
    wasmtime_config_wasm_tail_call_set(config, true);
    wasmtime_config_wasm_exceptions_set(config, true);
    return wasm_engine_new_with_config(config);
}

bool bone_wasm_host_serialize(const BoneWasmHostRequest *request, uint8_t **bytes,
    size_t *length, BoneWasmHostOutcome *outcome) {
    *bytes = NULL;
    *length = 0;
    if (!request_valid(request, outcome)) return false;
    wasm_engine_t *engine = new_engine(request);
    if (engine == NULL) {
        set_error(outcome, "cannot create the Wasm engine");
        return false;
    }
    wasmtime_module_t *module = NULL;
    wasmtime_error_t *error = wasmtime_module_new(engine, request->bytes, request->length,
        &module);
    wasm_byte_vec_t serialized = {0};
    if (error != NULL) {
        set_engine_error(outcome, "cannot compile module", error, NULL);
    } else if ((error = wasmtime_module_serialize(module, &serialized)) != NULL) {
        set_engine_error(outcome, "cannot serialize module", error, NULL);
    } else if ((*bytes = malloc(serialized.size == 0 ? 1 : serialized.size)) == NULL) {
        set_error(outcome, "out of memory");
    } else {
        memcpy(*bytes, serialized.data, serialized.size);
        *length = serialized.size;
    }
    wasm_byte_vec_delete(&serialized);
    if (module != NULL) wasmtime_module_delete(module);
    wasm_engine_delete(engine);
    return *bytes != NULL;
}

static void instantiate(Run *run);

/*
 * Compiles and instantiates the module once. The engine settings (stack size,
 * fuel metering) and the imports' shape are fixed here; the import functions
 * and contexts are taken from each call's request.
 */
static void compile(Run *run) {
    const BoneWasmHostRequest *request = run->request;
    BoneWasmHostOutcome *outcome = run->outcome;
    run->stack_bytes = request->stack_bytes;
    run->metered = request->fuel != 0;
    run->import_count = request->import_count;
    run->engine = new_engine(request);
    run->linker = run->engine == NULL ? NULL : wasmtime_linker_new(run->engine);
    if (run->linker == NULL) {
        set_error(outcome, "cannot create the Wasm engine");
        return;
    }
    wasmtime_error_t *error = NULL;
    if (request->serialized != NULL) {
        /* Compiled for another engine, it is refused, and compiled again. */
        error = wasmtime_module_deserialize(run->engine, request->serialized,
            request->serialized_length, &run->module);
        if (error != NULL) {
            wasmtime_error_delete(error);
            error = NULL;
            run->module = NULL;
        }
    }
    if (run->module == NULL) {
        error = wasmtime_module_new(run->engine, request->bytes, request->length,
            &run->module);
    }
    if (error != NULL) {
        set_engine_error(outcome, "cannot compile module", error, NULL);
        return;
    }
    if (define_imports(run, run->linker)) instantiate(run);
}

/* Gives the run a store and an instance of the compiled module in it, in
   place of those it had. */
static void instantiate(Run *run) {
    BoneWasmHostOutcome *outcome = run->outcome;
    run->instantiated = false;
    if (run->store != NULL) wasmtime_store_delete(run->store);
    run->store = wasmtime_store_new(run->engine, NULL, NULL);
    if (run->store == NULL) {
        set_error(outcome, "cannot create the Wasm engine");
        return;
    }
    run->context = wasmtime_store_context(run->store);
    wasmtime_error_t *error = NULL;
    /* The budget is for the entry call; instantiation has its own. */
    if (run->metered) {
        error = wasmtime_context_set_fuel(run->context, INSTANTIATION_FUEL);
        if (error != NULL) {
            set_engine_error(outcome, "cannot set the fuel budget", error, NULL);
            return;
        }
    }

    wasm_trap_t *trap = NULL;
    error = wasmtime_linker_instantiate(run->linker, run->context, run->module,
        &run->instance, &trap);
    if (error != NULL || trap != NULL) {
        set_engine_error(outcome, "cannot instantiate module", error, trap);
        return;
    }
    wasmtime_extern_t memory;
    wasmtime_extern_t alloc;
    if (!wasmtime_instance_export_get(run->context, &run->instance, BONE_WASM_EXPORT_MEMORY,
            strlen(BONE_WASM_EXPORT_MEMORY), &memory)
        || memory.kind != WASMTIME_EXTERN_MEMORY
        || !wasmtime_instance_export_get(run->context, &run->instance, BONE_WASM_EXPORT_ALLOC,
            strlen(BONE_WASM_EXPORT_ALLOC), &alloc)
        || alloc.kind != WASMTIME_EXTERN_FUNC) {
        set_error(outcome, "module does not export its memory and allocator");
        return;
    }
    run->memory = memory.of.memory;
    run->alloc = alloc.of.func;
    run->instantiated = true;
}

/*
 * Calls one export of the instance. The module resets its heap, call depth,
 * and failure globals at every exported call, so calls do not see
 * one another's state; the host resets its own and the call's limits here.
 */
static void call_entry(Run *run) {
    const BoneWasmHostRequest *request = run->request;
    BoneWasmHostOutcome *outcome = run->outcome;
    wasmtime_val_t *arguments = NULL;
    wasm_trap_t *trap = NULL;
    run->host_failed = false;
    run->out_of_fuel = false;
    for (size_t index = 0; index < request->import_count; ++index) {
        run->bindings[index].import = &request->imports[index];
    }
    wasmtime_extern_t entry;
    if (!wasmtime_instance_export_get(run->context, &run->instance, request->entry,
            strlen(request->entry), &entry) || entry.kind != WASMTIME_EXTERN_FUNC) {
        set_error(outcome, "module does not export '%s'", request->entry);
        return;
    }

    wasmtime_extern_t depth_limit;
    wasmtime_val_t depth_value = {
        .kind = WASMTIME_I64,
        .of.i64 = request->call_depth_limit > (size_t)INT64_MAX
            ? INT64_MAX : (int64_t)request->call_depth_limit,
    };
    if (!wasmtime_instance_export_get(run->context, &run->instance,
            BONE_WASM_EXPORT_CALL_DEPTH_LIMIT, strlen(BONE_WASM_EXPORT_CALL_DEPTH_LIMIT),
            &depth_limit) || depth_limit.kind != WASMTIME_EXTERN_GLOBAL) {
        set_error(outcome, "module does not export its call-depth limit");
        return;
    }
    wasmtime_error_t *error = wasmtime_global_set(run->context, &depth_limit.of.global,
        &depth_value);
    if (error != NULL) {
        set_engine_error(outcome, "cannot set the call-depth limit", error, NULL);
        return;
    }

    /* Set after instantiation, so the limit bounds growth and never refuses
       the module's initial memory. */
    wasmtime_store_limiter(run->store, request->memory_bytes == 0
            || request->memory_bytes > (uint64_t)INT64_MAX
            ? -1 : (int64_t)request->memory_bytes, -1, -1, -1, -1);
    if (request->fuel != 0) {
        error = wasmtime_context_set_fuel(run->context, request->fuel);
        if (error != NULL) {
            set_engine_error(outcome, "cannot set the fuel budget", error, NULL);
            return;
        }
    }
    if (request->argument_count != 0) {
        arguments = malloc(request->argument_count * sizeof(*arguments));
        int64_t *prepared = request->prepare == NULL ? NULL
            : calloc(request->argument_count, sizeof(*prepared));
        if (arguments == NULL || (request->prepare != NULL && prepared == NULL)) {
            free(arguments);
            free(prepared);
            set_error(outcome, "out of memory");
            return;
        }
        BoneWasmHostCall call = {.run = run};
        if (prepared != NULL && !request->prepare(request->prepare_context, &call, prepared)) {
            free(arguments);
            free(prepared);
            read_failure(run, &run->instance, NULL, NULL);
            return;
        }
        for (size_t index = 0; index < request->argument_count; ++index) {
            arguments[index].kind = WASMTIME_I64;
            arguments[index].of.i64 = prepared != NULL ? prepared[index]
                : request->arguments[index];
        }
        free(prepared);
    }
    wasmtime_val_t result;
    error = wasmtime_func_call(run->context, &entry.of.func, arguments,
        request->argument_count, &result, 1, &trap);
    if (error != NULL || trap != NULL) {
        read_failure(run, &run->instance, error, trap);
    } else {
        outcome->status = BONE_WASM_HOST_RETURNED;
        outcome->value = result.of.i64;
    }
    free(arguments);
    if (request->fuel != 0) {
        error = wasmtime_context_get_fuel(run->context, &outcome->fuel_left);
        if (error != NULL) wasmtime_error_delete(error);
    }
}

static bool request_valid(const BoneWasmHostRequest *request, BoneWasmHostOutcome *outcome) {
    if (outcome == NULL) return false;
    memset(outcome, 0, sizeof(*outcome));
    if (request == NULL || request->bytes == NULL || request->entry == NULL
        || (request->argument_count != 0 && request->arguments == NULL
            && request->prepare == NULL)
        || (request->import_count != 0 && request->imports == NULL)) {
        set_error(outcome, "invalid Wasm host request");
        return false;
    }
    return true;
}

/* The run's thread: runs one job after the other. */
static void *serve(void *context) {
    Run *run = context;
    (void)pthread_mutex_lock(&run->mutex);
    while (!run->closing) {
        if (run->job == NULL) {
            (void)pthread_cond_wait(&run->changed, &run->mutex);
            continue;
        }
        (void)pthread_mutex_unlock(&run->mutex);
        run->job(run);
        (void)pthread_mutex_lock(&run->mutex);
        run->job = NULL;
        (void)pthread_cond_signal(&run->changed);
    }
    (void)pthread_mutex_unlock(&run->mutex);
    return NULL;
}

/*
 * The engine runs Wasm on the calling thread's stack, so the thread must
 * really have the stack the engine is told it may use. A dedicated thread
 * makes that independent of how the process was started. It is kept until the
 * run is closed: handing it a call costs far less than starting one.
 */
static bool start_thread(Run *run, size_t stack_bytes) {
    if (stack_bytes > SIZE_MAX - HOST_STACK_HEADROOM - STACK_GRANULARITY) {
        set_error(run->outcome, "requested Wasm stack is too large");
        return false;
    }
    size_t stack = (stack_bytes + HOST_STACK_HEADROOM + STACK_GRANULARITY - 1)
        / STACK_GRANULARITY * STACK_GRANULARITY;
    pthread_attr_t attributes;
    if (pthread_mutex_init(&run->mutex, NULL) == 0) {
        if (pthread_cond_init(&run->changed, NULL) == 0) {
            if (pthread_attr_init(&attributes) == 0) {
                run->threaded = pthread_attr_setstacksize(&attributes, stack) == 0
                    && pthread_create(&run->thread, &attributes, serve, run) == 0;
                (void)pthread_attr_destroy(&attributes);
            }
            if (!run->threaded) (void)pthread_cond_destroy(&run->changed);
        }
        if (!run->threaded) (void)pthread_mutex_destroy(&run->mutex);
    }
    if (!run->threaded) {
        set_error(run->outcome, "cannot start a thread with a %zu-byte stack", stack);
    }
    return run->threaded;
}

/* Runs the function on the run's thread and waits until it returns. */
static void run_on_thread(Run *run, void (*job)(Run *run), const BoneWasmHostRequest *request,
    BoneWasmHostOutcome *outcome) {
    run->request = request;
    run->outcome = outcome;
    (void)pthread_mutex_lock(&run->mutex);
    run->job = job;
    (void)pthread_cond_signal(&run->changed);
    while (run->job != NULL) (void)pthread_cond_wait(&run->changed, &run->mutex);
    (void)pthread_mutex_unlock(&run->mutex);
    run->request = NULL;
    run->outcome = NULL;
}

bool bone_wasm_host_open(const BoneWasmHostRequest *request,
    BoneWasmHostInstance **instance, BoneWasmHostOutcome *outcome) {
    if (instance == NULL) return false;
    *instance = NULL;
    if (!request_valid(request, outcome)) return false;
    Run *run = calloc(1, sizeof(*run));
    if (run != NULL) {
        run->bindings = request->import_count == 0 ? NULL
            : calloc(request->import_count, sizeof(*run->bindings));
    }
    if (run == NULL || (request->import_count != 0 && run->bindings == NULL)) {
        free(run);
        set_error(outcome, "out of memory");
        return false;
    }
    run->outcome = outcome;
    if (start_thread(run, request->stack_bytes)) run_on_thread(run, compile, request, outcome);
    if (!run->instantiated) {
        if (outcome->status != BONE_WASM_HOST_ERROR) {
            set_error(outcome, "cannot instantiate module");
        }
        bone_wasm_host_close(run);
        return false;
    }
    *instance = run;
    return true;
}

bool bone_wasm_host_call(BoneWasmHostInstance *instance,
    const BoneWasmHostRequest *request, BoneWasmHostOutcome *outcome) {
    if (!request_valid(request, outcome)) return false;
    if (instance == NULL || !instance->instantiated
        || request->stack_bytes != instance->stack_bytes
        || (request->fuel != 0) != instance->metered
        || request->import_count != instance->import_count) {
        set_error(outcome, "Wasm host request does not match the instance");
        return false;
    }
    run_on_thread(instance, call_entry, request, outcome);
    return outcome->status != BONE_WASM_HOST_ERROR;
}

bool bone_wasm_host_set_memory(BoneWasmHostInstance *instance,
    const BoneWasmHostRequest *request, BoneWasmHostOutcome *outcome) {
    if (!request_valid(request, outcome)) return false;
    if (instance == NULL) return false;
    uint64_t pages = request->memory_bytes / WASM_PAGE;
    if (instance->instantiated
        && wasmtime_memory_size(instance->context, &instance->memory) > pages) {
        run_on_thread(instance, instantiate, request, outcome);
    }
    if (!instance->instantiated) return false;
    uint64_t size = wasmtime_memory_size(instance->context, &instance->memory);
    if (size >= pages) return true;
    wasmtime_store_limiter(instance->store, -1, -1, -1, -1, -1);
    uint64_t before = 0;
    wasmtime_error_t *error = wasmtime_memory_grow(instance->context, &instance->memory,
        pages - size, &before);
    if (error != NULL) {
        set_engine_error(outcome, "cannot give the module its memory", error, NULL);
        return false;
    }
    return true;
}

bool bone_wasm_host_global(BoneWasmHostInstance *instance, const char *name, int64_t *value) {
    wasmtime_val_t found;
    if (instance == NULL || !instance->instantiated
        || !read_global(instance, &instance->instance, name, &found)) return false;
    *value = found.of.i64;
    return true;
}

bool bone_wasm_host_instance_memory(BoneWasmHostInstance *instance, const uint8_t **data,
    size_t *size) {
    if (instance == NULL || !instance->instantiated) return false;
    *data = wasmtime_memory_data(instance->context, &instance->memory);
    *size = wasmtime_memory_data_size(instance->context, &instance->memory);
    return true;
}

void bone_wasm_host_close(BoneWasmHostInstance *instance) {
    if (instance == NULL) return;
    if (instance->threaded) {
        (void)pthread_mutex_lock(&instance->mutex);
        instance->closing = true;
        (void)pthread_cond_signal(&instance->changed);
        (void)pthread_mutex_unlock(&instance->mutex);
        (void)pthread_join(instance->thread, NULL);
        (void)pthread_cond_destroy(&instance->changed);
        (void)pthread_mutex_destroy(&instance->mutex);
    }
    if (instance->linker != NULL) wasmtime_linker_delete(instance->linker);
    if (instance->module != NULL) wasmtime_module_delete(instance->module);
    if (instance->store != NULL) wasmtime_store_delete(instance->store);
    if (instance->engine != NULL) wasm_engine_delete(instance->engine);
    free(instance->bindings);
    free(instance);
}

void bone_wasm_host_outcome_free(BoneWasmHostOutcome *outcome) {
    if (outcome == NULL) return;
    free(outcome->failure_message);
    memset(outcome, 0, sizeof(*outcome));
}
