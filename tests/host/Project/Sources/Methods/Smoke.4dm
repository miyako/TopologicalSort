//%attributes = {"invisible":true}
var $ignored : Integer
var $parameter; $name; $target; $prefix; $suffix : Text
var $folderPath : Text
var $request; $result; $report : Object
var $tool : cs.Toposort.DAG
var $requestFile; $statusFile; $renamedExecutable; $graphFile; $resultFile : 4D.File
var $scratch : 4D.Folder
var $cases : Collection
var $invalid : Variant
var $cycle : Collection
var $encodedOrder; $encodedLevels : Text
var $orderBlob; $levelBlob : Blob
var $edgeBlob : Blob
var $i; $paused : Integer
var HOST_StatusFile : 4D.File
var HOST_Phase : Text
var HOST_PreviousHandler : Text
$ignored:=Get database parameter(User param value; $parameter)
If (Is Windows)
	$requestFile:=File($parameter; fk platform path)
Else
	$requestFile:=File($parameter; fk posix path)
End if
$request:=JSON Parse($requestFile.getText())
If (Is Windows)
	$statusFile:=File($request.status; fk platform path)
Else
	$statusFile:=File($request.status; fk posix path)
End if
$statusFile.setText("{\"success\":false,\"phase\":\"starting\"}")
HOST_StatusFile:=$statusFile
HOST_Phase:="constructor"
HOST_PreviousHandler:=Method called on error(ek local)
ON ERR CALL("Host_error"; ek local)
$target:="macOS-universal"
If (Is Windows)
	$target:="Windows-x64"
End if
$tool:=cs.Toposort.DAG.new($target)
$report:=New object("success"; True; "finished"; False; "cases"; New collection)
$report.compiled:=$tool._cli.compiled
HOST_Phase:="renamed executable"
If (Is Windows)
	$renamedExecutable:=File($request.executable; fk platform path)
Else
	$renamedExecutable:=File($request.executable; fk posix path)
End if
$report.renamedExecutable:=cs.Toposort._Process.new().execute($renamedExecutable; New collection("--version"))
If (Not($report.renamedExecutable.ok))
	$report.success:=False
End if
HOST_Phase:="feature cases"
If ($request.expectCompiled#$report.compiled)
	$report.success:=False
End if
// 1. Text ids, one chain. Names are sent as raw JSON text, not unescaped here.
$result:=$tool.sort(New collection(New collection("night"; "day"); New collection("day"; "sun")); Null)
$report.cases.push($result)
If (Not($result.ok) | Not($result.value.acyclic))
	$report.success:=False
End if
// 2. Isolated nodes supplied through the options Object.
$result:=$tool.sort(New collection(New collection("b"; "c")); New object("nodes"; New collection("a"; "b"; "c")))
$report.cases.push($result)
If (Not($result.ok) | Not($result.value.acyclic))
	$report.success:=False
End if
// 3. Integer ids.
$result:=$tool.sort(New collection(New collection(3; 1); New collection(1; 2)); Null)
$report.cases.push($result)
If (Not($result.ok) | Not($result.value.acyclic))
	$report.success:=False
End if
// 4. Binary transport, normalised to Collections for JSON status reporting.
HOST_Phase:="binary blob build"
BASE64 DECODE("AAAAAAEAAAAAAAAAAgAAAAEAAAACAAAA"; $edgeBlob)
HOST_Phase:="binary feature call"
$result:=$tool.sortBlob($edgeBlob; 3; Null)
If ($result.ok)
	If ($result.value.acyclic)
		HOST_Phase:="binary result decode"
		$orderBlob:=$result.value.order
		$levelBlob:=$result.value.levels
		BASE64 ENCODE($orderBlob; $encodedOrder)
		BASE64 ENCODE($levelBlob; $encodedLevels)
		$result.value:=New object("protocol"; $result.value.protocol; "acyclic"; $result.value.acyclic; "nodes"; $result.value.nodes; "edges"; $result.value.edges; "order"; $encodedOrder; "levels"; $encodedLevels)
	End if
End if
$report.cases.push($result)
If (Not($result.ok))
	$report.success:=False
End if
HOST_Phase:="cycle"
$result:=$tool.sort(New collection(New collection("a"; "b"); New collection("b"; "c"); New collection("c"; "a")); Null)
$report.cycle:=$result
If ($result.ok | ($result.error.code#"cycle_detected"))
	$report.success:=False
End if
HOST_Phase:="invalid input"
$result:=$tool.sort(New collection(New collection("a")); Null)
$report.invalid:=$result
If ($result.ok | ($result.error.code#"cli_error"))
	$report.success:=False
End if
$result:=$tool.version()
$report.version:=$result
If (Not($result.ok))
	$report.success:=False
Else
	If ($result.value.version#"21.0.0")
		$report.success:=False
	End if
End if
HOST_Phase:="missing executable"
$result:=cs.Toposort._CLI.new("missing-cli"; $target).execute(New collection("--version"))
$report.missing:=$result
If ($result.error.code#"missing_executable")
	$report.success:=False
End if
$result:=cs.Toposort.DAG.new("unsupported-arm-target").version()
$report.unsupported:=$result
If ($result.error.code#"unsupported_architecture")
	$report.success:=False
End if
HOST_Phase:="launch failure"
$result:=cs.Toposort._Process.new().execute($requestFile; New collection)
$report.launch:=$result
If ($result.error.code#"launch_failed")
	$report.success:=False
End if
HOST_Phase:="malformed protocol"
$result:=$tool._reply(New object("ok"; True; "stdout"; "not json"; "stderr"; ""; "exitCode"; 0))
$report.protocol:=$result
If ($result.error.code#"invalid_protocol")
	$report.success:=False
End if
$report.protocolTypes:=New collection
For each ($name; New collection("{\"protocol\":true,\"message\":\"invalid\"}"; "{\"protocol\":false,\"message\":\"invalid\"}"))
	$result:=$tool._reply(New object("ok"; True; "stdout"; $name; "stderr"; ""; "exitCode"; 0))
	$report.protocolTypes.push($result)
	If ($result.ok | ($result.error.code#"invalid_protocol"))
		$report.success:=False
	End if
End for each
$result:=$tool._reply(New object("ok"; True; "stdout"; "{\"protocol\":null,\"message\":\"invalid\"}"; "stderr"; ""; "exitCode"; 0))
$report.protocolNull:=$result
If ($result.ok | ($result.error.code#"invalid_protocol"))
	$report.success:=False
End if
$report.protocolScalars:=New collection
For each ($name; New collection("true"; "false"; "null"; "1"; "[]"))
	$result:=$tool._reply(New object("ok"; True; "stdout"; $name; "stderr"; ""; "exitCode"; 0))
	$report.protocolScalars.push($result)
	If ($result.ok | ($result.error.code#"invalid_protocol"))
		$report.success:=False
	End if
End for each
HOST_Phase:="File argument"
$scratch:=Folder(Temporary folder; fk platform path).folder("toposort-host-"+Generate UUID)
$scratch.create()
$graphFile:=$scratch.file("graph.json")
$resultFile:=$scratch.file("result.json")
$graphFile.setText("{\"edges\":[[\"a\",\"b\"],[\"b\",\"c\"]]}"; "UTF-8")
$result:=cs.Toposort._CLI.new("toposort"; $target).execute(New collection("sort"; "--format"; "json"; "--input"; $graphFile; "--output"; $resultFile))
$report.fileArgument:=$result
If (Not($result.ok))
	$report.success:=False
End if
$report.rejectedArguments:=New collection
HOST_Phase:="scalar arguments"
For each ($invalid; New collection(123; 1.25; True; False; Null; Current date; Current time; New collection; New object))
	$result:=cs.Toposort._Process.new().execute($requestFile; New collection($invalid))
	$report.rejectedArguments.push(New object("type"; Value type($invalid); "result"; $result))
	If ($result.ok | ($result.error.code#"invalid_argument"))
		$report.success:=False
	End if
End for each
$report.rejectedNul:=New collection
HOST_Phase:="NUL arguments"
For each ($name; New collection(Char(0)+"prefix"; "middle"+Char(0)+"suffix"; "trailing"+Char(0)))
	$result:=cs.Toposort._Process.new().execute($requestFile; New collection($name))
	$report.rejectedNul.push($result)
	If ($result.ok | ($result.error.code#"invalid_argument"))
		$report.success:=False
	End if
End for each
$report.missingFile:=cs.Toposort._Process.new().execute(Null; New collection)
$report.missingArguments:=cs.Toposort._Process.new().execute($requestFile; Null)
If ($report.missingFile.ok | ($report.missingFile.error.code#"invalid_argument"))
	$report.success:=False
End if
If ($report.missingArguments.ok | ($report.missingArguments.error.code#"invalid_argument"))
	$report.success:=False
End if
HOST_Phase:="Folder argument"
$result:=cs.Toposort._CLI.new("toposort"; $target).execute(New collection("sort"; "--format"; "json"; "--input"; $graphFile; "--output"; $scratch))
$report.folderArgument:=$result
If ($result.ok | ($result.exitCode#2))
	$report.success:=False
End if
$scratch.delete(Delete with contents)
$report.finished:=True
ON ERR CALL(HOST_PreviousHandler; ek local)
$statusFile.setText(JSON Stringify($report))
HOST_StatusFile:=Null
HOST_Phase:=""
HOST_PreviousHandler:=""
QUIT 4D
