# Stress Baselines

The runner generates deterministic sparse generic-call, repeated validated-execution,
and multi-file package workloads. Functional outcomes and generated SHA-256 values
are portable gates. The checked wall-time ceilings are intentionally broad and are
used as hard per-case safety deadlines on **every** run (currently 30s, unchanged).
The scheduled Ubuntu release workflow also retains `--enforce-time` wall-time
checking. A cutoff fails; it is not a skipped or completed workload.

Run locally from the repository root:

```sh
python3 tests/stress/run_stress.py \
  --bone build-release/bone \
  --baseline tests/stress/baselines.json \
  --work-dir build-release/stress
```

The runner generates 1000 declarations, 250 tests, and a 128-file package, checks
each generated SHA-256 against the baseline, runs `bone` on each workload with the
baseline ceiling as a timeout, and checks the expected summary line. Compiler
stdout is spooled to a temporary file; stderr is passed through. The locale is
forced to C; any sanitizer environment is inherited.

`--print-hashes` writes only the generated hashes as JSON to stdout. To run one
workload while diagnosing, add `--case generic_chain` (or `validated_tests` /
`package`); the default runs all three.

Baseline hash or threshold changes require review and an explanation of the changed
generator, semantics, or expected host performance.

## Hand-run benchmarks

`memory/run.py` times the memory benchmarks in `memory/` (see its docstring;
`docs/wasm-backend.md` records the results). `json/run.py` times
`examples/json` on generated 1 MB and 10 MB documents in the interpreter,
`--wasm` and `--wasm -O`, printing the median wall time and peak resident
memory, and checks the output against Python's json module;
`examples/json/README.md` records the results:

```sh
python3 tests/stress/json/run.py --bone build-release/bone
```
