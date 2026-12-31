# TopologicalSort — Design Specification

Status: implemented for version 0.1.0. This document is the contract for the
component, its bundled CLI, and the acceptance pipeline. Where the submitted
proposals disagree, the decision and rationale are recorded in §2.

## 1. Identity and scope

Validate these identifiers exactly (case-sensitive):

| Surface | Value |
| --- | --- |
| GitHub repository | `miyako/TopologicalSort` |
| `template.json.repository`, `package.json.name` | `TopologicalSort` |
| Component root | `component/TopologicalSort/` |
| 4D project | `Project/TopologicalSort.4DProject` |
| Catalog base name / UUID | `TopologicalSort` / `3DB069F0E7395257AA2B9D053B26BB16` |
| Host namespace | `Toposort` |
| Feature class | `DAG` (host calls `cs.Toposort.DAG`) |
| CLI executable | `toposort` (`toposort.exe` on Windows) |
| Language | C++17, standard library only |
| Packed component | `TopologicalSort.4dbase` in `TopologicalSort.4DZ` |
| Release tag / artifact | `0.1.0` (prefix-free SemVer) / `dist/TopologicalSort.zip` |

The component provides one operation: a deterministic Kahn topological sort of
a directed graph. It is a synchronous, one-shot, CLI-backed 4D component. There
is no resident server, callback registration, database state, or ORDA schema
concern in the component itself.

## 2. Decisions taken from the proposals

The four review documents proposed overlapping but different designs. This
implementation keeps what matters for a robust first release and deliberately
defers the rest.

* **One-shot process per sort, not a resident engine.** This follows the
  "quickdraw" model. Each call serializes inputs, runs the bundled executable
  through `4D.SystemWorker`, and decodes one result. This keeps host lifetime,
  cancellation, and thread-safety simple and matches the template's 30-second
  bounded process model.
* **C++17, standard library only, single implementation.** The repository was
  initialized for C++; this release ships only that implementation. No Rust
  and no Go variants are present.
* **Files and native JSON, rather than a new binary protocol.** The decisive
  cost in the proposals was payload transport. This version uses temporary
  files plus native `JSON Stringify` / `JSON Parse` for id/label data, and a
  raw little-endian `int32` edge list for the high-volume path. `JSON Parse` in
  4D produces collections in native code, so the adapter does not loop over
  edges. The proposal's framed binary SoA/CSR headers, magic numbers, stats
  envelopes, and capability negotiation are deferred; a protocol version field
  already reserves that extension.
* **Node identities are raw JSON tokens.** Integer and string ids are interned
  by their exact token text. This avoids a second unescape/escape pass and
  keeps 4D and CLI identities identical. That has one visible consequence:
  differently escaped spellings of the same JSON string are distinct ids (for
  example `"a"` and `"\u0061"`). Hosts should send canonical strings; the 4D
  adapter does.
* **Minimal public API.** `version()`, `sort(edges; options)` and
  `sortBlob(edges; nodeCount; options)` cover the demonstrated use cases. The
  proposal's `sortText`, `sortNamed`, `sortFile`, `capabilities`, options such
  as `order`, `edgeDirection`, `duplicates`, `cyclePath`, and `maxMemoryMB`, and
  detailed timing statistics are not part of version 0.1.0.
* **Cycles are results, not invalid input.** If a cycle exists, the CLI exits 0
  with an acyclic:false summary and writes one cycle to the output. The 4D
  adapter reports that as `ok:false` with `error.code:"cycle_detected"` and the
  cycle in `error.cycle` (or `error.cycle` as a Blob in the binary path).
  Malformed input remains a nonzero CLI failure.
* **Parallelism is opportunistic and deterministic.** Wide levels are split
  across a bounded thread count, but outputs are canonicalized after such a
  level, so the same graph gives the same result for every thread count. This
  matches the proposals' "level-canonical" idea without making it mandatory.
* **Readable diagnostics over stderr statistics.** The single JSON error object
  on stderr is machine-readable. Statistics/timing output is deferred because a
  host can measure total call time and no proposal established a stable
  statistics schema.
* **No vendored third-party code.** The CLI uses only the C++ standard library
  and OS facilities already present on the three supported targets. No extra
  license notices are required beyond the template MIT license.

## 3. Architecture

```
4D host
  cs.Toposort.DAG            feature validation, serialization, decoding
    └─ cs._CLI               resolves /RESOURCES/bin/<platform>/toposort
         └─ cs._Process      quoting, launch, timeout, envelope integrity
              └─ toposort   native C++17 executable
                   ├─ JSON parser / interner
                   ├─ CSR builder
                   └─ Kahn engine
```

The executable is packaged at `component/TopologicalSort/Resources/bin/`:

* macOS: `macOS/toposort` — a universal Mach-O executable containing x86_64
  and arm64 slices.
* Windows: `Windows/toposort.exe` — x64, statically linked C++ runtime.

`_CLI` never searches `PATH`, never invokes a shell and never downloads or
modifies executables. It accepts only a lowercase CLI basename, resolves the
platform-specific resource using virtual `/RESOURCES` paths, and requires:

* macOS: constructor target `"macOS-universal"` (empty target is not used by
  `DAG`; the public API always supplies the platform target).
* Windows: constructor target `"Windows-x64"` exactly. Windows ARM64 is not a
  supported native target.
* Any other host OS: `unsupported_platform`.

`_Process` accepts only Text, File and Folder arguments, rejects embedded NUL
with a strict search, quotes every argument for the platform CRT
(argv) convention, and executes with `dataType:"text"`, UTF-8,
`hideWindow:true`, `timeout:30` and `currentDirectory:file.parent`. Stdin is
closed. `timeout` counts in seconds. The worker's exit status is re-read for
up to two seconds because 4D can publish it just after `wait()` returns.

The 4D API is synchronous. There is no cancellation handle. A slow call is
bounded by the 30-second process timeout and will surface as a process error.

## 4. Host API

All paths below are component-internal. A host calls the namespaced class
`cs.Toposort.DAG`.

### 4.1 Constructor

```4d
$dag := cs.Toposort.DAG.new($target)
```

`$target` is `"macOS-universal"` on macOS and `"Windows-x64"` on Windows.
The constructor does not launch the process. The target is validated on each
call.

### 4.2 `version() -> Object`

Runs `toposort --version` and returns the standard process envelope. On
success:

```json
{
  "ok": true,
  "stdout": "{\"protocol\":1,\"version\":\"0.1.0\"}\n",
  "stderr": "",
  "exitCode": 0,
  "value": {"protocol": 1, "version": "0.1.0"}
}
```

### 4.3 `sort(edges : Collection; options : Object) -> Object`

`edges` is a Collection of edges. Each edge is either `[from; to]` or an
object with `from` and `to` (any key order). `from` precedes `to` in the
result. Self-loops and duplicate edges are allowed. `edges:Null` returns
`invalid_argument` before launching. There is no 4D-side validation of each
edge; the CLI validates the serialized graph and reports malformed content
through the process envelope.

IDs may be Integers or Text. Integer ids are serialized as JSON numbers;
Text ids as JSON strings. Identity is the exact serialized token, so integer
`1` and string `"1"` are different nodes, as are differently escaped spellings
of the same string. `sort` uses native `JSON Stringify` on a temporary
`{"nodes":[...],"edges":[...]}` file, then native `JSON Parse` on the result
file. No 4D loop runs per edge.

`options` may be Null or an Object:

* `nodes`: a Collection of extra IDs that must exist even when they have no
  edges. These are sent before the edges and therefore receive lower internal
  indices. Duplicate IDs are the same node.
* `threads`: numeric, passed to the CLI. `0` means automatic. Values above 64
  or non-integers are rejected by the CLI as invalid arguments.
* All other keys are currently ignored.

Levels are always returned by the JSON path. The result is:

```json
{
  "order": ["a", "b"],
  "levels": [0, 1, 2]
}
```

`levels[i]` is the offset in `order` at which level `i` begins; a final sentinel
equals the number of nodes. For an empty graph: `order:[]`, `levels:[0]`.
Nodes in the same level do not depend on each other. With an acyclic graph the
host receives:

```
ok:true, stdout:<summary>, stderr:"", exitCode:0,
value:{protocol:1, acyclic:true, nodes:N, edges:M, order:[...], levels:[...]}
```

### 4.4 `sortBlob(edges : Blob; nodeCount; options : Object) -> Object`

The fast path for graphs that already live in binary form. `edges` is a raw
Blob of little-endian unsigned 32-bit pairs `(from, to)` with IDs
`0 .. nodeCount-1`. Its size must be a multiple of 8. `nodeCount` is a numeric
value (`0` is valid; negative and non-numeric values are rejected). Options are
the same as for `sort`.

Success:

* `value.order`: raw Blob of little-endian uint32 IDs in output order.
* `value.levels`: raw Blob of little-endian uint32 offset values.
* The rest of `value` is the summary fields, plus `ok`, `stdout`, `stderr`,
  `exitCode` as in §4.3.

These Blobs are not `VARIABLE TO BLOB` data and have no 4D header. Raw Int32
results can be read with `BLOB TO LONGINT(blob; offset; PC byte ordering)`.

Cycle: `ok:false`, `error.code:"cycle_detected"`, `error.cycle` is a Blob of
little-endian uint32 IDs following the cycle direction (or a Collection in the
JSON path). Malformed binary data is reported by the CLI as `cli_error`.

### 4.5 Result envelope

| Field | Meaning |
| --- | --- |
| `ok` | True only for a successful process run with a valid protocol reply |
| `stdout` / `stderr` | Captured text, preserved on failures where the process ran |
| `exitCode` | Integer process exit status; absent for pre-launch failures |
| `value` | Parsed protocol object on success |
| `error` | `{code, message[, cycle, details]}` on failure |

`error.code` values:

* `cycle_detected` — the graph has a cycle. `value` still carries the summary
  (without `order`/`levels`), and `error.cycle` carries one cycle.
* `cli_error` — the executable exited nonzero. `error.message` is its stderr;
  the original stderr remains in `stderr`.
* `invalid_argument` — the 4D API or process adapter rejected the arguments
  before or during preparation (missing Collection/File, unsupported argument
  type, NUL).
* `missing_executable`, `unsupported_architecture`, `unsupported_platform`,
  `launch_failed`, `process_error`, `process_terminated`.
* `invalid_protocol` — stdout was not JSON, wrong protocol type/version, or the
  result file was not a JSON object. Process output fields are preserved.

Feature validation never fabricates a successful result. `_reply` captures JSON
parse errors with a local `ON ERR CALL` and restores the previous handler.

## 5. CLI protocol 1

Every process run produces exactly one JSON summary on stdout or one JSON
error on stderr. Normal output files are separate.

### 5.1 Version

```
toposort --version
```

stdout: `{"protocol":1,"version":"0.1.0"}\n`, exit 0. Any other top-level
invocation, including missing arguments, returns usage error `invalid_arguments`.

### 5.2 Sort

```
toposort sort --format json|int32 --input F --output F
       [--nodes N] [--levels F] [--threads N]
```

Rules:

* `--format`, `--input`, `--output` are required and nonempty.
* `--format json` is the text protocol. `--nodes` and `--levels` are rejected
  in this mode; JSON output always includes levels.
* `--format int32` requires `--nodes N` (0 .. 2^31-1). `--levels` is optional.
* `--threads` is an unsigned integer 0..64; `0` (or omission) means automatic
  (up to 8 threads, or 1 on machines with fewer than 4 hardware threads).
* Unknown, repeated or valueless flags and unpaired arguments return
  `invalid_arguments`.
* `-` as `--input` reads stdin; `-` as `--output` discards the result but
  still validates and reports the summary; `-` as `--levels` skips writing
  level offsets.
* On success stdout is always exactly:

```
{"protocol":1,"acyclic":true,"nodes":N,"edges":M}\n
```

  or `"acyclic":false` for a cycle. Exit status is 0 in both cases.
* On failure nothing is written to stdout, a single JSON object is written to
  stderr, and the exit status is 2:

```
{"protocol":1,"error":{"code":"invalid_input","message":"malformed JSON graph"}}\n
```

  Error codes: `invalid_input`, `invalid_arguments`, `limit_exceeded`,
  `io_error`, `out_of_memory`, `internal`.

### 5.3 JSON graph input

A UTF-8 JSON object, with an optional UTF-8 BOM. It must contain an `edges`
array exactly once and may contain a `nodes` array. Unknown or repeated keys
are rejected. At least the `edges` key is required; `{"nodes":[...]}` alone is
invalid.

```
{"nodes":[id, ...],"edges":[edge, ...]}
```

* A node id is a JSON string or JSON integer token: optional `-`, one or more
  digits, no leading zeros, no decimal point or exponent. Strings may contain
  any JSON escape; the raw quoted token is the node identity.
* An edge is `[from, to]` or `{"from":id, "to":id}` with both keys once and no
  extra keys.
* Trailing non-whitespace is invalid.
* Duplicate edges are counted as given. A self-loop produces a cycle.
* IDs not in `nodes` but present in edges are added implicitly.

### 5.4 JSON result toward a file

Acyclic: `{"order":[...],"levels":[0,...]}` — the file has no trailing
newline. For a cycle: `{"order":[...],"levels":[]}` where `order` is one cycle
in edge order. `order` entries are the original raw id tokens.

### 5.5 Binary input and output

Input (`--format int32`) is raw little-endian uint32 pairs, 8 bytes per edge.
There is no magic or header. The file size must be a multiple of 8, `--nodes`
must be present and every endpoint must be less than `N`. The payload may also
be provided on stdin using `--input -`.

Output is a raw little-endian uint32 array. Without `--levels`, no levels file
is written. With `--levels F`, the offsets are written to `F` (or skipped for
`-`). For a cycle, the result file holds cycle IDs and the levels file is empty.
Output `-` skips the result file. A failing sort never writes partial result
data to a normal output path.

### 5.6 Limits

* `nodes` and `edges` each at most `2^31-1`.
* JSON graph text is held in memory; there is no streaming parser.
* Input size not divisible by 8 in binary mode is `invalid_input`.
* Input file open/read failures and output write failures are `io_error`.
* Allocation failure is caught and reported as `out_of_memory` (the process
  cannot guarantee graceful recovery after arbitrary allocation failures).
* The host applies a 30-second process timeout. It is not extended for larger
  graphs; callers must size work accordingly.

## 6. Algorithm

1. **Parse and intern.** JSON ids are hashed with FNV-1a over the raw token
   bytes into an open-addressed table (power-of-two size, ≤ 0.5 load factor
   after growth). Names borrow slices of the input text; no unescape/copy is
   done. Binary input skips interning and uses IDs directly.
2. **Build CSR.** Two flat arrays: `start` (V+1 offsets) and `target` (E
   successor indices). Outdegree is counted, prefix-summed, then edges are
   scattered in input order.
3. **Compute indegrees.** A vector of atomic uint32 counters is incremented per
   target during CSR construction.
4. **Kahn with levels.** The output array doubles as the FIFO queue. Initially
   all zero-indegree nodes, in index order, form level 0. For each level, all
   outgoing edges of its nodes are relaxed. Nodes that become zero-indegree are
   appended to the next level.
5. **Parallel wide levels.** If a level contains at least 65,536 edges and at
   least 2 threads, its nodes are partitioned by cumulative outdegree. Worker
   threads decrement indegrees with relaxed atomics and collect newly ready
   nodes locally; the main thread concatenates the per-thread buffers. After
   every such (parallel-capable) level the newly appended section is sorted by
   node index with `std::sort`, which makes the result independent of thread
   count. Narrow levels use a plain load/store loop without atomics.
6. **Levels.** A `levels` vector stores the start offset of each level and, at
   the end, the total order size. It is cleared for a cycle.
7. **Cycle.** If fewer than V nodes are emitted, each unsorted node still has an
   unsorted predecessor. A predecessor array is built from edges whose both
   endpoints are unsorted, then a walk follows predecessors until a node
   repeats; the extracted loop is reversed to follow edge direction. The
   result order is replaced by that cycle and `acyclic` is false.
8. **Output.** JSON mode emits the raw id tokens in order plus level offsets.
   Int32 mode emits uint32 arrays.

Complexity is O(V + E) expected time (hashing/CSR/Kahn) and O(V + E) memory.
The JSON parser is hand-written and single-pass. The only non-deterministic
step is thread scheduling within a wide level; the post-level sort removes it
from the output. Input order (node interning order and edge order) determines
the choice among equally valid topological orders for narrow levels. The JSON
mode and binary mode define node indices differently and therefore need not
produce the same order for the same abstract graph, but each is deterministic
for its input.

### 6.1 Duplicate and self-loop semantics

Duplicates are retained in the CSR and indegree counts; Kahn is still correct.
A self-loop increments its node's indegree and prevents it from ever becoming
ready. There is no deduplication mode in version 0.1.0.

## 7. Testing and acceptance

| Check | How it is exercised |
| --- | --- |
| Native unit vectors | `tests/test_cli.py` drives the selected native CLI through JSON stdin/file, int32, levels, cycles, invalid arguments, malformed UTF-8 |
| CLI contract smoke | `tests/cli-contract.json` is executed by `scripts/build_cli.py`; it contains feature success and failure vectors plus `--version` |
| Randomized/binary | `tests/check_toposort.py <binary>` checks cycles, isolated nodes, thread-count invariance, wide levels, JSON edge cases |
| Source 4D host | `tests/host/contract.json` + `Smoke.4dm`, run by `scripts/test_4d.py` with real tool4d and the component placed in a host's `Components/` |
| Compilation | `scripts/compile_component.py` runs real `Compile project` for x86_64 generic and arm64 macOS library |
| Package | `scripts/package_component.py` creates the `.4dbase`/`.4DZ`/ZIP, strips source, and `--unpack-test` loads the unpacked compiled component |
| Compiled host | `scripts/test_4d.py --component <unpacked .4dbase>` requires `Is compiled mode` true and all feature/execution assertions |
| Signing | `release-policy.json` lists versions; macOS notarization and Windows Authenticode are only run by the release pipeline when listed |

The 4D host fixture covers: text ids, integer ids, isolated `options.nodes`,
cycle reporting, malformed graph (`cli_error` + exit 2), version, binary
`sortBlob` (raw input via base64, base64 comparisons of raw output),
protocol wrong type/version, non-JSON replies, missing executable, unsupported
architecture, launch failure, nine scalar argument types, three NUL placements,
Null File/Collection arguments, File and Folder argument handling, and exact
successful process envelopes. The runner requires `success:true`,
`finished:true` and the exact compiled mode.

A pass on the local machine is limited evidence: it establishes macOS ARM64
(and the existing native CLI targets that were actually executed). Intel macOS
and Windows native execution/4D evidence are established by CI only. Local
package acceptance is not a release-ready claim.

## 8. Release and signing

Version and tag are the same prefix-free SemVer (`0.1.0`). `scripts/bump_release.py`
and the **Bump version** workflow own source version surfaces. **Build** runs
only on `main` with no inputs, derives the version from source, checks the
dispatch SHA, assembles all three native targets, compiles and host-tests the
unpacked component, and then signs per `release-policy.json`.

`release-policy.json`:

```json
{
  "schema": 1,
  "apple_notarized_versions": ["0.1.0"],
  "windows_authenticode_versions": ["0.1.0"]
}
```

* Apple: `scripts/sign_release.py` uses six Actions secrets: Developer ID
  certificate and password, keychain password, notarytool Apple ID, team ID
  and app-specific password. It uses hardened runtime and timestamp, waits for
  notarization `Accepted`, and verifies the final signed ZIP's unpacked
  compiled component.
* Windows: the central `miyako/4d-windows-signing` service signs the CLI. The
  deriving repository must enroll its repository ID, caller workflow refs, OIDC
  subjects and CLI file name in that service's policy, and must carry the
  `windows-signing.yml` canary pinned at revision `8c4ca99...` or later. The
  signed Windows binary is verified in the central workflow and bound into the
  final release evidence.
* Signing gates are never bypassed and a failed or unavailable signer stops
  publication. Only a version listed in the corresponding policy list gets
  that signing step.

The release artifact is `dist/TopologicalSort.zip` with adjacent
`TopologicalSort.acceptance.json`, produced from the exact accepted SHA.
Publication requires repository variable `FOURD_ENABLED=true` for hosted
compiled-component acceptance. The four workflows are **CI**, **Bump version**,
**Build** and the manual **Windows signing canary**. The repository must
contain the six Apple secret names even while the signing policy is unsigned;
for this release all six are present and both platforms are listed.

## 9. Compatibility and limitations

* Supported component runtime: 4D 20/21 hosts on macOS and Windows that support
  `4D.SystemWorker`, temp files and `Is compiled mode`. The compiled component
  is built with the pinned tool4d version from `package.json.tool`.
* No Linux 4D target; no Windows ARM64; no 32-bit hosts.
* Synchronous 30-second timeout; no cancellation API; no server mode.
* 4D `Integer` is not used for the binary node count; the API takes a numeric
  value and validates it in the CLI.
* Node labels are compared as raw serialized tokens, not Unicode-normalized.
* The JSON parser accepts JSON integer/string ids but not object/null/boolean
  ids, decimal numbers, or non-UTF-8 text.
* In the binary interface, the `--nodes` count and every endpoint are checked;
  isolated nodes exist because the count is explicit.
* The JSON result includes level boundaries, not per-node levels; consumers can
  derive the level index from the offsets.
* The design intentionally does not emit statistics/timing or a binary frame
  header in protocol 1.

## 10. Evidence expected from a release run

A complete release report names the repository, namespace/class/CLI/language,
accepted commit SHA, version, workflow run ID and phase, the effective policy,
tool4d version/hash, artifact path and SHA256, adjacent acceptance evidence,
and per-check status. `passed` means executed for that revision and platform;
`not_run` is not a pass. Required checks include native CLI builds for all
three targets, hosted source and compiled 4D acceptance, and signing proofs
when the version is listed. A partially validated local ZIP must not be
described as release-ready.
