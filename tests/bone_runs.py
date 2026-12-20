"""What the scripts that run a Bone program many times share: a pool of
workers, a program built once and run from its module, and arguments split
into balanced batches.

A Bone program run under `bone run --wasm` is compiled to WebAssembly and
compiled again by Wasmtime on every launch; built once with `bone build`,
its module is only compiled by Wasmtime. Launches cost that compilation, so
the scripts pass many arguments to each and run independent launches in
parallel.
"""

import concurrent.futures
import os
import subprocess

# A run takes at most 256 arguments; leave room for options.
LIMIT = 250


def add_jobs(parser):
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 1,
                        help="processes to run at once (default: the processor count)")


def pool(jobs):
    """A pool of worker processes. Processes rather than threads: what a
    worker does with a result, parsing it and reducing it to what is
    compared, takes Python's lock, and a small worker starts processes
    faster than a large script."""
    return concurrent.futures.ProcessPoolExecutor(max_workers=max(1, jobs))


def run(command, **keywords):
    """Runs command; its output. Raises when it exits with an error."""
    done = subprocess.run(command, capture_output=True, **keywords)
    if done.returncode != 0:
        raise RuntimeError(f"{' '.join(command[:4])} exited with {done.returncode}: "
                           f"{done.stderr.decode(errors='replace')[-4000:]}")
    return done.stdout


def built(bone, path, module, optimized=False, compiler=None):
    """Builds the program at path into module with `bone build`, or with the
    Bone compiler's back end when compiler names its module; module."""
    if compiler is None:
        run([bone, "build"] + (["-O"] if optimized else []) + [path, "-o", module])
        return module
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    relative = os.path.relpath(os.path.abspath(path), root)
    out = os.path.dirname(os.path.abspath(module))
    report = run([bone, "run", compiler, "--dir=source=" + root, "--dir=prelude=" + os.path.join(root, "src"),
                  "--dir=out=" + out, "--", "--build", relative]).decode("utf-8", "replace")
    if not report.startswith(f"@@ {relative} built "):
        raise RuntimeError(f"the Bone compiler does not build {relative}:\n{report}")
    os.replace(os.path.join(out, relative.replace("/", "_") + ".wasm"), module)
    return module


class Program:
    """A Bone program: a module.wasm `bone run` executes, or a source
    package or file it interprets."""

    def __init__(self, bone, target):
        self.bone = bone
        self.target = target

    def run(self, options, arguments):
        """Its output for `bone run OPTIONS TARGET -- ARGUMENTS`."""
        return run([self.bone, "run"] + list(options) + [self.target, "--"] + list(arguments))


def size(root, unit):
    """The bytes of Bone source a unit below root names: a file, or the
    files of a directory and its subdirectories."""
    path = os.path.join(root, unit)
    if os.path.isfile(path):
        return os.path.getsize(path)
    total = 0
    for directory, _, names in os.walk(path):
        total += sum(os.path.getsize(os.path.join(directory, name))
                     for name in names if name.endswith(".bone"))
    return total


def batches(root, units, limit=LIMIT):
    """units split into as few batches of at most limit as fit, of about
    the same bytes of source: the largest first, each into the batch that
    holds the fewest bytes and has room."""
    if not units:
        return []
    count = (len(units) + limit - 1) // limit
    filled = [[0, []] for _ in range(count)]
    sizes = {unit: size(root, unit) for unit in units}
    for unit in sorted(units, key=lambda unit: (-sizes[unit], unit)):
        batch = min((batch for batch in filled if len(batch[1]) < limit), key=lambda batch: batch[0])
        batch[0] += sizes[unit]
        batch[1].append(unit)
    return [batch[1] for batch in filled]
