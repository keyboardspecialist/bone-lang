// Runs one corpus run's built module through host/bone.mjs and reports it the
// way `bone run` does: output on stdout, a failure on stderr, and the exit
// status program.main returns.
//
//     node js_host.mjs <module.wasm> '{"key": "case/run", "args": [...], "config": {...},
//         "dirs": {"name": "path"}, "roots": "paths" or "maps"}'
//
// Arguments are the run's program arguments, converted by the entry's
// parameter types where that is plain (Int64, Bool, Text); a run whose
// arguments are written Bone values gives JavaScript values in VALUES instead.

import fs from 'fs';
import path from 'path';
import { instantiate, BoneFailure } from '../../host/bone.mjs';

const VALUES = (() => {
    const every = [42n, true, 'Ada Lovelace', { x: 1n, y: 2n }, { circle: [2n] }, [1n, 2n, 3n],
        new Map([['tea', 3n], ['cake', 5n]]), { some: ['Ada "the first" ☃'] }, 3n];
    const replace = (at, value) => every.map((item, index) => (index === at ? value : item));
    const split = { first: 1n, second: 2n };
    return {
        'entry_arguments/every_kind': every,
        'entry_arguments/other_forms': [-7, false, '', { y: -2n, x: 5n }, { rectangle: [2n, 3n] }, [],
            new Map(), 'none', 10],
        'entry_arguments/unicode_text': replace(2, '日本語 café ☃ "quoted"'),
        'entry_arguments/payload_free_variant': replace(4, 'dot'),
        'entry_arguments/rest_three': [...every, 'one', 'two words', '--three'],
        'entry_arguments/refinement_lowest': replace(8, 1n),
        'entry_arguments/refinement_rejected': replace(8, 11n),
        'entry_arguments/refinement_rejected_zero': replace(8, 0n),
        'entry_arguments/too_few': every.slice(0, 8),
        'entry_arguments/missing_field': replace(3, { x: 1n }),
        'entry_arguments/unknown_field': replace(3, { x: 1n, y: 2n, z: 3n }),
        'entry_arguments/unknown_variant': replace(4, { hexagon: [2n] }),
        'entry_refined_arguments/holds': [{ second: 20n, first: 30n },
            { even: [{ first: 1n, second: 2n }] }, 1n, 100n],
        'entry_refined_arguments/fields_in_declaration_order': [{ second: 200n, first: 0n }, 'nothing'],
        'entry_refined_arguments/parameters_in_order': [{ first: 1n, second: 200n }, 'nothing', 0n],
        'entry_refined_arguments/refined_record_rejected': [split, { even: [{ first: 5n, second: 2n }] }],
        'entry_refined_arguments/representation_before_value': [split,
            { even: [{ first: 5n, second: 200n }] }],
        'entry_refined_arguments/map_value_rejected': [split, { named: [{ a: 1n, b: 300n }] }],
        'entry_refined_arguments/generic_field_predicate_fails': [split,
            { paired: [[1n, { item: 0n }]] }],
        'entry_refined_arguments/generic_field_rejected': [split, { paired: [[1n, { item: 500n }]] }],
        'entry_refined_arguments/rest_items_in_order': [split, 'nothing', 3n, 101n, 0n],
        'bytes_entry_argument/hexadecimal': [new Uint8Array([0x00, 0x61])],
        'bytes_entry_argument/decimal_and_empty_spacing': [new Uint8Array([1, 255, 7])],
        'bytes_entry_argument/empty': [new Uint8Array()],
    };
})();

function plain(description, args) {
    const data = description.parameters.filter((parameter) =>
        description.types[parameter.type].kind !== 11);
    return args.map((text, at) => {
        const parameter = data[Math.min(at, data.length - 1)];
        let type = description.types[parameter.type];
        if (type.kind === 5) type = description.types[type.members[0].type];
        if (type.kind === 0 && /^-?[0-9]+$/.test(text)) return BigInt(text);
        if (type.kind === 1 && (text === 'true' || text === 'false')) return text === 'true';
        return text;
    });
}

// The tree below directory as a Map root: paths to bytes, or null for directories.
function load(directory, map = new Map(), prefix = '') {
    for (const name of fs.readdirSync(directory).sort()) {
        const key = prefix + name;
        const full = path.join(directory, name);
        if (fs.statSync(full).isDirectory()) {
            map.set(key, null);
            load(full, map, `${key}/`);
        } else {
            map.set(key, new Uint8Array(fs.readFileSync(full)));
        }
    }
    return map;
}

// Replaces the tree below directory with the Map's.
function store(directory, map) {
    // rmSync since Node 14.14; rmdirSync no longer removes files after Node 16.
    const remove = fs.rmSync ? (full) => fs.rmSync(full, { recursive: true, force: true })
        : (full) => fs.rmdirSync(full, { recursive: true });
    for (const name of fs.readdirSync(directory)) remove(path.join(directory, name));
    for (const [key, value] of [...map].sort(([left], [right]) => left.length - right.length)) {
        const full = path.join(directory, ...key.split('/'));
        if (value === null) fs.mkdirSync(full, { recursive: true });
        else {
            fs.mkdirSync(path.dirname(full), { recursive: true });
            fs.writeFileSync(full, value);
        }
    }
}

async function main() {
    const [modulePath, specText] = process.argv.slice(2);
    const spec = JSON.parse(specText);
    const roots = Object.entries(spec.dirs || {}).map(([name, directory]) =>
        [name, spec.roots === 'maps' ? load(directory) : directory]);
    const program = await instantiate(fs.readFileSync(modulePath),
        { configuration: spec.config || {}, directories: new Map(roots) });
    const { description } = program;
    const args = VALUES[spec.key] || plain(description, spec.args || []);
    try {
        return program.main(args);
    } catch (error) {
        if (error instanceof BoneFailure) {
            process.stderr.write(`${error}\n`);
            return 1;
        }
        if (error instanceof TypeError) {
            process.stderr.write(`bone: ${error.message}\n`);
            return 2;
        }
        throw error;
    } finally {
        if (spec.roots === 'maps') {
            for (const [name, map] of roots) store(spec.dirs[name], map);
        }
    }
}

main().then((status) => { process.exitCode = status; }, (error) => {
    process.stderr.write(`${error && error.stack || error}\n`);
    process.exitCode = 99;
});
