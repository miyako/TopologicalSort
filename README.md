# toposort

A 4D component (CLI-backed, from miyako/4d-component-template) that runs Kahn's
topological sort in C++17. API: [DAG](component/toposort/Documentation/Classes/DAG.md).

## Design

* `4D.SystemWorker` + temporary files. `_CLI` and `_Process` are unchanged from the template.
* Collections go through native `JSON Stringify` / `JSON Parse`; Blobs are passed as raw Int32.
* Flat CSR adjacency, the output array doubles as the queue, software prefetch.
* Levels with 65,536+ edges are split across threads (atomic in-degrees) when 4+ cores exist.
* Such levels are sorted by internal node index, so output does not depend on thread count.

## Protocol 1

`toposort sort --format json|int32 --input F --output F [--nodes N --levels F] [--threads N]`

stdout: `{"protocol":1,"acyclic":bool,"nodes":N,"edges":M}`. The output file holds the
order, or one cycle when `acyclic` is false.

## Status

Tested on Linux x64 (g++ 13): randomized correctness, ASan/UBSan, TSan
(`python3 tests/check_toposort.py <binary>`). Not yet done:

* Compiling or running any 4D code; macOS and Windows builds.
* Parallel speed-up: the test machine had one core.
* Template host fixtures (`Smoke.4dm`, `contract.json`), `tests/test_cli.py` and a
  success vector in `tests/cli-contract.json` still need to replace the greeting ones.
