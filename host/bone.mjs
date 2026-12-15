// Runs a module `bone build` wrote, in Node.js or a browser, through the
// module interface in docs/wasm-backend.md ("Module interface", version 1).
// No dependencies; needs WebAssembly with the BigInt integration.
//
//     import { instantiate, BoneFailure } from './bone.mjs';
//     const program = await instantiate(bytes, { write, writeError, configuration });
//     const result = program.run(['2', 3n]);   // BigInt, or undefined for -> ()
//     const status = program.main(['2', 3n]);  // the exit status `bone run` uses
//
// A failure of the program throws a BoneFailure, as does a refined argument
// whose predicate does not hold, which the module checks itself; an argument
// that does not fit its type throws a TypeError. Both carry the message `bone
// run` prints.

const VERSION = 1;

// Kinds in the description's type table.
const INT64 = 0, BOOL = 1, TEXT = 2, UNIT = 3, TUPLE = 4, LIST = 5, MAP = 6,
    RECORD = 7, ENUM = 8, DISTINCT = 9, REFINED = 10, CAPABILITY = 11, BYTES = 14;

const CODES = {
    1: 'BONE-RUNTIME-INVALID-REQUEST', 4: 'BONE-RUNTIME-TYPE-INVARIANT',
    5: 'BONE-RUNTIME-UNBOUND-OPERATION', 6: 'BONE-RUNTIME-HOST-ERROR',
    7: 'BONE-RUNTIME-INTEGER-OVERFLOW', 8: 'BONE-RUNTIME-DIVISION-BY-ZERO',
    9: 'BONE-RUNTIME-STEP-LIMIT', 10: 'BONE-RUNTIME-CALL-DEPTH-LIMIT',
    11: 'BONE-RUNTIME-VALUE-LIMIT', 12: 'BONE-RUNTIME-TEXT-LIMIT',
    13: 'BONE-RUNTIME-HOST-CALL-LIMIT', 14: 'BONE-RUNTIME-NO-MATCH', 15: 'BONE-RUNTIME-PANIC',
    16: 'BONE-RUNTIME-REACHED-UNREACHABLE', 17: 'BONE-RUNTIME-REQUIRE-FALLBACK-RETURNED',
    18: 'BONE-RUNTIME-REQUIRE-VIOLATION', 19: 'BONE-RUNTIME-ENSURE-VIOLATION',
    20: 'BONE-RUNTIME-REFINEMENT-VIOLATION', 21: 'BONE-RUNTIME-INTERNAL',
    22: 'BONE-RUNTIME-FAILS-VIOLATION', 23: 'BONE-RUNTIME-UNHANDLED-FAILURE',
    24: 'BONE-RUNTIME-INDEX-OUT-OF-RANGE', 25: 'BONE-RUNTIME-KEY-NOT-FOUND',
    26: 'BONE-RUNTIME-INVARIANT-VIOLATION', 27: 'BONE-RUNTIME-DECREASES-VIOLATION',
    28: 'BONE-RUNTIME-BYTE-OUT-OF-RANGE',
};
const UNBOUND_OPERATION = 5, HOST_ERROR = 6, TYPE_INVARIANT = 4;

const ESCAPES = { '"': '\\"', '\\': '\\\\', '\n': '\\n', '\r': '\\r', '\t': '\\t' };

const encoder = new TextEncoder();
const decoder = new TextDecoder();

/**
 * A Bone runtime failure, located in the program's source, or (from main) an
 * application error such as BONE-RUN-002, located at the program.
 */
export class BoneFailure extends Error {
    constructor(code, message, file, line, column, offset) {
        super(message);
        this.name = 'BoneFailure';
        this.code = code;       // e.g. 'BONE-RUNTIME-INTEGER-OVERFLOW'
        this.file = file;       // the source file, as `bone build` was given it
        this.line = line;
        this.column = column;
        this.offset = offset;   // byte offset from the start of the file
    }

    /** The line `bone run` prints to standard error, without the newline. */
    toString() {
        if (this.code.startsWith('BONE-RUN-')) {
            return `bone: application error [${this.code}] ${this.file}: ${this.message}`;
        }
        return `bone: runtime error [${this.code}] ${this.file}:${this.line}:${this.column}: ${this.message}`;
    }
}

// The custom section `bone`, decoded.
function describe(bytes) {
    let at = 0;
    const number = () => {
        let value = 0, scale = 1, byte;
        do {
            if (at >= bytes.length) throw new Error('the module\'s description is malformed');
            byte = bytes[at++];
            value += (byte & 0x7f) * scale;
            scale *= 128;
        } while (byte & 0x80);
        return value;
    };
    const text = () => {
        const length = number();
        at += length;
        return decoder.decode(bytes.subarray(at - length, at));
    };
    const list = (item) => Array.from({ length: number() }, item);
    const member = () => ({ name: text(), type: number() });
    if (number() !== VERSION) {
        throw new Error('the module was written by an incompatible version of bone build');
    }
    const description = {
        program: text(), entry: text(), entryOffset: number(), result: number(),
        frameBytes: number(), parameters: list(member),
    };
    description.types = list(() => {
        const type = { kind: number(), written: text(), name: text() };
        if (type.kind === ENUM) type.variants = list(() => ({ name: text(), members: list(member) }));
        else type.members = list(member);
        return type;
    });
    description.files = list(() => ({ path: text(), start: number(), end: number() }));
    description.sourceLength = number();
    let line = 0;
    description.lines = list(() => (line += number()));
    return description;
}

// Where a source offset is, as `bone run` reports it.
function locate(description, offset) {
    let file = description.program, start = 0;
    for (const item of description.files) {
        if (offset >= item.start && offset <= item.end) {
            file = item.path;
            start = item.start;
            break;
        }
    }
    let line = 0, column = 0;
    if (offset <= description.sourceLength) {
        const starts = description.lines.filter((at) => at > start && at <= offset);
        line = 1 + starts.length;
        column = offset - (starts.length === 0 ? start : starts[starts.length - 1]) + 1;
    }
    return { file, line, column, offset: offset - start };
}

// A value as `bone run` shows one in a message.
function render(types, index, value) {
    const type = types[index];
    const each = (members, values) =>
        values.map((item, at) => render(types, members[at].type, item)).join(', ');
    switch (type.kind) {
        case INT64: return String(value);
        case BOOL: return String(value);
        case UNIT: return '()';
        case TEXT: return `"${decoder.decode(value).replace(/["\\\n\r\t]/g,
            (character) => ESCAPES[character])}"`;
        case BYTES: return `[${Array.from(value, (byte) =>
            `0x${byte.toString(16).padStart(2, '0')}`).join(', ')}]`;
        case TUPLE: return `(${each(type.members, value)})`;
        case RECORD:
            return value.length === 0 ? `${type.name} {}` : `${type.name} { ${value.map((item, at) =>
                `${type.members[at].name} = ${render(types, type.members[at].type, item)}`).join(', ')} }`;
        case ENUM: {
            const variant = type.variants[value.tag];
            const shown = `${type.name}.${variant.name}`;
            return variant.members.length === 0 ? shown : `${shown}(${each(variant.members, value.values)})`;
        }
        case DISTINCT: case REFINED:
            return `${type.name}(${render(types, type.members[0].type, value)})`;
        case LIST: return `[${value.map((item) => render(types, type.members[0].type, item)).join(', ')}]`;
        case MAP:
            return value.length === 0 ? '[:]' : `[${value.map(([key, item]) =>
                `${render(types, type.members[0].type, key)}: ${render(types, type.members[1].type, item)}`).join(', ')}]`;
        default: return type.written;
    }
}

/**
 * Compiles and instantiates a built module.
 *
 * source: the module's bytes (a BufferSource) or a WebAssembly.Module.
 * options.write(bytes): receives each Console.write's bytes (a Uint8Array);
 *   by default they go to standard output in Node and to console.log, a line
 *   at a time, elsewhere.
 * options.writeError(bytes): receives each ErrorConsole.write's bytes; by
 *   default they go to standard error in Node and to console.error, a line at
 *   a time, elsewhere.
 * options.configuration: what Configuration.read answers, as a Map or plain
 *   object from keys to texts (strings or Uint8Arrays); absent keys read none.
 */
export async function instantiate(source, options = {}) {
    const module = source instanceof WebAssembly.Module ? source : await WebAssembly.compile(source);
    const sections = WebAssembly.Module.customSections(module, 'bone');
    if (sections.length !== 1) throw new Error('the module has no Bone description');
    const description = describe(new Uint8Array(sections[0]));
    const { types, parameters } = description;
    const write = options.write || defaultWriter('stdout', (line) => console.log(line));
    const writeError = options.writeError || defaultWriter('stderr', (line) => console.error(line));
    const configuration = options.configuration instanceof Map ? options.configuration
        : new Map(Object.entries(options.configuration || {}));

    let exports = null;
    let values = [];            // the current call's data arguments, by position
    let hostFailure = null;     // set by an import that failed

    // Memory access; allocation can grow (and so replace) the buffer.
    const view = () => new DataView(exports.memory.buffer);
    const alloc = (size) => exports.bone_alloc(BigInt(size));
    const object = (slots) => {
        const address = alloc(8 * slots.length);
        const memory = view();
        slots.forEach((slot, at) => memory.setBigInt64(Number(address) + 8 * at, slot, true));
        return address;
    };
    const textAt = (pointer) => {
        const address = Number(pointer);
        const length = Number(view().getBigInt64(address, true));
        return new Uint8Array(exports.memory.buffer, address + 8, length).slice();
    };
    const placeText = (bytes) => {
        const address = alloc(8 + bytes.length);
        view().setBigInt64(Number(address), BigInt(bytes.length), true);
        new Uint8Array(exports.memory.buffer, Number(address) + 8, bytes.length).set(bytes);
        return address;
    };
    const place = (index, value) => {
        const type = types[index];
        const members = (list, items) => items.map((item, at) => place(list[at].type, item));
        switch (type.kind) {
            case INT64: return value;
            case BOOL: return value ? 1n : 0n;
            case UNIT: return 0n;
            case TEXT: case BYTES: return placeText(value);
            case TUPLE: case RECORD: return object(members(type.members, value));
            case ENUM: return object([BigInt(value.tag),
                ...members(type.variants[value.tag].members, value.values)]);
            case DISTINCT: case REFINED: return place(type.members[0].type, value);
            case LIST: {
                const items = value.map((item) => place(type.members[0].type, item));
                return object([0n, BigInt(items.length), BigInt(items.length), ...items]);
            }
            case MAP: {
                const slots = [];
                for (const [key, item] of value) {
                    slots.push(place(type.members[0].type, key), place(type.members[1].type, item));
                }
                const count = BigInt(value.length);
                return object([0n, count, count, ...slots]);
            }
        }
        throw new Error(`a value of ${type.written} cannot be placed`);
    };

    // An import's failure: the module has stored the call's span already.
    const fail = (code, message) => {
        hostFailure = { code, message };
        throw hostFailure;
    };
    const capability = (handle, name, operation) => {
        const parameter = parameters[Number(handle) - 1];
        if (!parameter || types[parameter.type].kind !== CAPABILITY || types[parameter.type].name !== name) {
            fail(UNBOUND_OPERATION, `capability operation '${operation}' is not allowed for this root`);
        }
    };
    const output = (writer, text) => {
        try {
            writer(textAt(text));
        } catch (error) {
            fail(HOST_ERROR, error instanceof Error ? error.message : String(error));
        }
    };
    const imports = {
        bone: {
            'bone:argument': (position) => place(parameters[Number(position)].type, values[Number(position)]),
            'Console.write': (handle, text) => {
                capability(handle, 'Console', 'write');
                output(write, text);
                return 0n;
            },
            'ErrorConsole.write': (handle, text) => {
                capability(handle, 'ErrorConsole', 'write');
                output(writeError, text);
                return 0n;
            },
            'Configuration.read': (handle, key) => {
                capability(handle, 'Configuration', 'read');
                const value = configuration.get(decoder.decode(textAt(key)));
                if (value === undefined) return object([0n]);
                if (typeof value !== 'string' && !(value instanceof Uint8Array)) {
                    fail(TYPE_INVARIANT, 'host operation result does not match its IR type');
                }
                return object([1n, placeText(typeof value === 'string' ? encoder.encode(value) : value)]);
            },
        },
    };
    const instance = await WebAssembly.instantiate(module, imports);
    exports = instance.exports;

    // Calls an export; a Bone failure comes back as a BoneFailure.
    const call = (name, ...argumentsOfCall) => {
        hostFailure = null;
        try {
            return exports[name](...argumentsOfCall);
        } catch (error) {
            const code = exports.bone_failure_code.value;
            if (code === 0 && error !== hostFailure) throw error;
            const message = code === 0 ? error.message
                : exports.bone_failure_message.value === 0n ? ''
                    : decoder.decode(textAt(exports.bone_failure_message.value));
            const where = locate(description, exports.bone_failure_span_start.value >>> 0);
            throw new BoneFailure(CODES[code || error.code] || 'BONE-RUNTIME-UNKNOWN', message,
                where.file, where.line, where.column, where.offset);
        } finally {
            if (!options.write) flush(write);
            if (!options.writeError) flush(writeError);
        }
    };

    // A JavaScript value as a value of the type; throws the reason it is not one.
    const convert = (index, value) => {
        const type = types[index];
        const member = (at) => type.members[at].type;
        const name = type.name || type.written;
        switch (type.kind) {
            case INT64:
                if (typeof value === 'number' && Number.isSafeInteger(value)) return BigInt(value);
                if (typeof value === 'bigint' && BigInt.asIntN(64, value) === value) return value;
                throw `expected an Int64 (a bigint or a safe integer), not ${shown(value)}`;
            case BOOL:
                if (typeof value === 'boolean') return value;
                throw `expected true or false, not ${shown(value)}`;
            case TEXT:
                if (typeof value === 'string') return encoder.encode(value);
                if (value instanceof Uint8Array) return value.slice();
                throw `expected a string, not ${shown(value)}`;
            case BYTES:
                if (value instanceof Uint8Array) return value.slice();
                throw `expected a Uint8Array for Bytes, not ${shown(value)}`;
            case UNIT:
                if (value === null || value === undefined) return null;
                throw `expected null for (), not ${shown(value)}`;
            case TUPLE:
                if (!Array.isArray(value) || value.length !== type.members.length) {
                    throw `expected an array of ${type.members.length} values for ${type.written}`;
                }
                return value.map((item, at) => convert(member(at), item));
            case LIST:
                if (!Array.isArray(value)) throw `expected an array for ${type.written}`;
                return value.map((item) => convert(member(0), item));
            case MAP: {
                const entries = value instanceof Map || Array.isArray(value) ? [...value]
                    : value !== null && typeof value === 'object' && types[member(0)].kind === TEXT
                        ? Object.entries(value) : null;
                if (entries === null) throw `expected a Map for ${type.written}`;
                const seen = new Set();
                return entries.map(([key, item]) => {
                    const converted = convert(member(0), key);
                    const shownKey = render(types, member(0), converted);
                    if (seen.has(shownKey)) throw `the key ${shownKey} is repeated`;
                    seen.add(shownKey);
                    return [converted, convert(member(1), item)];
                });
            }
            case RECORD: {
                if (value === null || typeof value !== 'object' || Array.isArray(value)) {
                    throw `expected an object for ${name}`;
                }
                const fields = new Array(type.members.length);
                for (const field of Object.keys(value)) {
                    const at = type.members.findIndex((item) => item.name === field);
                    if (at < 0) throw `${name} has no field '${field}'`;
                    fields[at] = convert(member(at), value[field]);
                }
                type.members.forEach((item, at) => {
                    if (!(at in fields)) throw `field '${item.name}' of ${name} is missing`;
                });
                return fields;
            }
            case ENUM: {
                const single = value !== null && typeof value === 'object' && Object.keys(value).length === 1;
                const chosen = typeof value === 'string' ? value : single ? Object.keys(value)[0] : null;
                if (chosen === null) throw `expected a variant name or { variant: [values] } for ${name}`;
                const tag = type.variants.findIndex((item) => item.name === chosen);
                if (tag < 0) throw `${name} has no variant '${chosen}'`;
                const variant = type.variants[tag];
                const payload = typeof value === 'string' ? [] : value[chosen];
                if (!Array.isArray(payload) || payload.length !== variant.members.length) {
                    throw `${name}.${chosen} takes ${variant.members.length} value(s), as an array`;
                }
                return { tag, values: payload.map((item, at) => convert(variant.members[at].type, item)) };
            }
            case DISTINCT: case REFINED:
                return convert(member(0), value);
            default:
                throw `a value of ${name} cannot be given as an argument`;
        }
    };

    /**
     * Calls the entry with one value per data parameter, in order. When the
     * last data parameter is a List, it takes every value left over.
     */
    const run = (args = []) => {
        const data = parameters.map((parameter, position) => ({ parameter, position }))
            .filter(({ parameter }) => types[parameter.type].kind !== CAPABILITY);
        const last = data[data.length - 1];
        const rest = last && types[last.parameter.type].kind === LIST;
        const fixed = rest ? data.length - 1 : data.length;
        if (args.length < fixed || (!rest && args.length > fixed)) {
            const signature = data.map(({ parameter }) =>
                `${parameter.name}: ${types[parameter.type].written}`).join(', ');
            throw new TypeError(`${description.entry} takes ${rest ? 'at least ' : ''}${fixed} ` +
                `argument${fixed === 1 ? '' : 's'}, but ${args.length} ${args.length === 1 ? 'was' : 'were'} given (${signature})`);
        }
        values = [];
        data.forEach(({ parameter, position }, at) => {
            const items = rest && at === fixed ? args.slice(fixed) : [args[at]];
            const type = rest && at === fixed ? types[parameter.type].members[0].type : parameter.type;
            const converted = items.map((item, offset) => {
                try {
                    return convert(type, item);
                } catch (reason) {
                    if (typeof reason !== 'string') throw reason;
                    throw new TypeError(`argument ${at + offset + 1} for '${parameter.name}: ` +
                        `${types[type].written}': ${reason}`);
                }
            });
            values[position] = rest && at === fixed ? converted : converted[0];
        });
        // Capability handles are parameter positions, counted from 1.
        const handles = parameters.map((parameter, position) => BigInt(position + 1))
            .filter((_, position) => types[parameters[position].type].kind === CAPABILITY);
        const result = call(description.entry, ...handles);
        return description.result === 0 ? undefined : result;
    };

    /**
     * Calls the entry as run does and returns the exit status `bone run`
     * would use: 0 for -> (), the result for an Int64 from 0 to 255. Any other
     * Int64 throws a BoneFailure with the code BONE-RUN-002.
     */
    const main = (args = []) => {
        const result = run(args);
        if (result === undefined) return 0;
        if (result >= 0n && result <= 255n) return Number(result);
        throw new BoneFailure('BONE-RUN-002', 'entrypoint Int64 result is outside 0 through 255',
            description.program, 0, 0, 0);
    };

    return { description, instance, run, main };
}

function shown(value) {
    return typeof value === 'string' ? JSON.stringify(value) : typeof value === 'bigint' ? `${value}n`
        : Array.isArray(value) ? 'an array' : value === null ? 'null' : typeof value;
}

// Console output: Node's standard output or error (stream), or log (console.log
// or console.error) a line at a time.
function defaultWriter(stream, log) {
    const node = typeof process === 'object' && process[stream];
    if (node && typeof node.write === 'function') return (bytes) => { node.write(bytes); };
    const lines = new TextDecoder();
    let pending = '';
    const write = (bytes) => {
        pending += lines.decode(bytes, { stream: true });
        const end = pending.lastIndexOf('\n');
        if (end >= 0) {
            log(pending.slice(0, end));
            pending = pending.slice(end + 1);
        }
    };
    write.flush = () => {
        pending += lines.decode();
        if (pending !== '') log(pending);
        pending = '';
    };
    return write;
}

function flush(write) {
    if (typeof write.flush === 'function') write.flush();
}
