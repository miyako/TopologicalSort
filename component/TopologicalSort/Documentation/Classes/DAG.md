# DAG

Topological sort (Kahn) in a bundled native CLI. Host namespace: `cs.Toposort`.

```4d
var $dag : cs.Toposort.DAG
var $target : Text
$target:=Is Windows ? "Windows-x64" : "macOS-universal"
$dag:=cs.Toposort.DAG.new($target)

var $r : Object
$r:=$dag.sort([["compile"; "link"]; ["link"; "package"]]; {nodes: ["docs"]})
// $r.value.order  = ["docs"; "compile"; "link"; "package"]
// $r.value.levels = [0; 1; 2; 3; 4]

// From ORDA, without a 4D loop (lower-case names "from" and "to" are required)
$r:=$dag.sort(ds.Dependency.all().extract("beforeID"; "from"; "afterID"; "to"))
```

## sort(edges; options)

* `edges`: `[from; to]` pairs or `{from; to}` objects. `from` comes first in the order.
* ids: Integer or Text. IDs are interned by their raw JSON token, so text ids are
  case- and diacritic-sensitive and `1` differs from `"1"`.
* `options.nodes`: ids that may have no edges. `options.threads`: numeric, `0`
  means automatic, otherwise 1–64.
* Returns `value.order` and `value.levels` (`levels[i]` is the start offset of
  level `i`, with a final sentinel). For a cycle the call has `ok:False`,
  `error.code:"cycle_detected"` and `error.cycle` in edge direction.

## sortBlob(edges; nodeCount; options)

`edges` is a raw Blob of little-endian Int32 pairs with ids `0..nodeCount-1`.
`nodeCount` is a numeric node count. Build the Blob without a 4D header, for
example with `LONGINT TO BLOB`:

```4d
var $blob : Blob
var $offset; $i : Integer
SET BLOB SIZE($blob; $from.length*8)
For ($i; 0; $from.length-1)
  LONGINT TO BLOB($from[$i]; $blob; PC byte ordering; $offset)
  LONGINT TO BLOB($to[$i]; $blob; PC byte ordering; $offset)
End for
$r:=$dag.sortBlob($blob; $nodeCount; Null)
```

`value.order` and `value.levels` are raw Blobs of little-endian uint32 values.
Read a value with `BLOB TO LONGINT($blob; $offset; PC byte ordering)`. For a
cycle, `error.cycle` is a Blob of uint32 ids. Use this path for graphs that
already exist in binary form.

## Levels

`order[levels[i]]` up to `order[levels[i+1]-1]` form level `i`. Nodes in one level
do not depend on each other, so a host can dispatch them to preemptive workers.

## Version

`version()` runs `toposort --version` and returns
`{"protocol":1,"version":"21.0.0"}` in `value` on success.

## Errors

`ok:False` with `error.code`:

* `cycle_detected`: `error.cycle` holds one cycle, in edge direction.
* `cli_error`: `stderr` holds JSON (`invalid_input`, `limit_exceeded`, `io_error`, `out_of_memory`).
* Process codes from `_Process` (`missing_executable`, `process_terminated`, ...). Timeout is 30 s.
