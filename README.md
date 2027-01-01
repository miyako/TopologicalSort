# TopologicalSort

## Approved 4D component migration

- The root `Info.plist` is authoritative at `21.0.0`; its `CFBundleShortVersionString` and `CFBundleVersion` must match `template.json` and `package.json`.
- Release archives use `<name>.4dbase/Contents/`, including `Contents/Info.plist`, `Contents/Resources/`, `Contents/Libraries/`, and `Contents/<name>.4DZ`. Source component folders retain their original project layout.
- **Build** is the only release dispatch. Its `mode` input defaults to `patch`; the integrated bump job reads the plist, commits and pushes synchronized source, and preflight/build/publication use the resulting SHA and prefix-free tag. `bump-version.yml` is retired. Earlier text describing a separate Bump workflow or an old package layout is superseded by this contract.


A 4D component (CLI-backed, from miyako/4d-component-template) that runs Kahn's
topological sort in C++17. API: [DAG](component/TopologicalSort/Documentation/Classes/DAG.md).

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

## Host API

`cs.Toposort.DAG` exposes `version()`, `sort(edges; options)` and
`sortBlob(edges; nodeCount; options)`. See the class documentation for the
details and examples.

## Status

The source host fixture and compilation are exercised locally. The release
pipeline runs native macOS Intel/ARM and Windows x64 CLI jobs, packaging,
compiled-host acceptance and the signing gates from `release-policy.json`.
`DESIGN.md` is the full specification.

| Command | Output |
| --- | --- |
| `toposort --version` | `{"protocol":1,"version":"21.0.0"}` |

## Tests

```
python3 -m unittest discover -s tests -v
python3 tests/check_toposort.py build/macos-arm64/toposort
python3 scripts/test_4d.py --root . --tool4d <tool4d>
python3 scripts/compile_component.py --root . --tool4d <tool4d>
python3 scripts/package_component.py --root . --repository miyako/TopologicalSort --tag 21.0.0 --unpack-test
```

## Release conventions

Component tags are prefix-free SemVer, for example `0.1.0`, never `v0.1.0`.
They are independent of [Follow 4D version](https://blog.4d.com/follow-4d-version-a-smarter-way-to-manage-your-dependencies/)
host-aligned tags such as `20.2.3` for LTS and `20R3.2` for R releases.

```json
{"tag": "21.0.0"}
```

Signing follows `release-policy.json`; the six Apple secret names are set through
the user-owned-credential-setup-and-reuse procedure
(`scripts/set-release-secrets.sh`). The workflow contract is checked by
`scripts/workflow_contract.py` against `workflow-contract.json` with
`tooling/requirements-workflow.txt` installed.
