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
// $r.value.levels = [0; 2; 3; 4]

// From ORDA, without a 4D loop (lower-case names "from" and "to" are required)
$r:=$dag.sort(ds.Dependency.all().extract("beforeID"; "from"; "afterID"; "to"))
```

## sort(edges; options)

* `edges`: `[from; to]` pairs or `{from; to}` objects. `from` comes first in the order.
* ids: Integer or Text. Text ids are **case- and diacritic-sensitive**, unlike 4D comparison.
* `options.nodes`: ids that may have no edges. `options.threads`: 1–64, default automatic.

## sortBlob(edges; nodeCount; options)

`edges` is a `4D.Blob` of little-endian Int32 pairs with ids `0..nodeCount-1`.
`value.order` and `value.levels` are Blobs of Int32. Use this for millions of edges.

```4d
var $blob : Blob
var $offset; $i : Integer
SET BLOB SIZE($blob; $from.length*8)
For ($i; 0; $from.length-1)
  LONGINT TO BLOB($from[$i]; $blob; PC byte ordering; $offset)
  LONGINT TO BLOB($to[$i]; $blob; PC byte ordering; $offset)
End for
$r:=$dag.sortBlob(4D.Blob.new($blob); $nodeCount)
```

## Levels

`order[levels[i]]` up to `order[levels[i+1]-1]` form level `i`. Nodes in one level
do not depend on each other, so a host can dispatch them to preemptive workers.

## Errors

`ok:False` with `error.code`:

* `cycle_detected`: `error.cycle` holds one cycle, in edge direction.
* `cli_error`: `stderr` holds JSON (`invalid_input`, `limit_exceeded`, `io_error`, `out_of_memory`).
* Process codes from `_Process` (`missing_executable`, `process_terminated`, ...). Timeout is 30 s.
