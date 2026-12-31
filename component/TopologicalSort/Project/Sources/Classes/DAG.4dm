property _cli : cs._CLI

Class constructor($target : Text)
	This._cli:=cs._CLI.new("toposort"; $target)

Function version()->$result : Object
	$result:=This._reply(This._cli.execute(New collection("--version")))

// $edges: [[from; to]; ...] or [{from; to}; ...]; ids are Integer or Text
// $options: {nodes: Collection (isolated ids); threads: Integer}
Function sort($edges : Collection; $options : Object)->$result : Object
	var $folder : 4D.Folder
	var $input; $output : 4D.File
	var $nodes : Collection
	var $payload : Variant
	If ($edges=Null)
		return This._fail("invalid_argument"; "edges Collection is required")
	End if
	$nodes:=New collection
	If ($options#Null)
		If ($options.nodes#Null)
			$nodes:=$options.nodes
		End if
	End if
	$folder:=This._scratch()
	$input:=$folder.file("graph.json")
	$output:=$folder.file("result.json")
	// Native serialisation: no 4D loop over the edges
	$input.setText(JSON Stringify(New object("nodes"; $nodes; "edges"; $edges)); "UTF-8")
	$result:=This._run(New collection("sort"; "--format"; "json"; "--input"; $input; "--output"; $output); $options)
	If ($result.ok)
		$payload:=JSON Parse($output.getText("UTF-8"))
		If (Value type($payload)#Is object)
			$result:=This._fail("invalid_protocol"; "Result file is not a JSON object")
		Else
			If ($result.value.acyclic)
				$result.value.order:=$payload.order
				$result.value.levels:=$payload.levels
			Else
				This._cycle($result; $payload.order)
			End if
		End if
	End if
	$folder.delete(Delete with contents)

// Fastest path. $edges: little-endian Int32 pairs (from, to), ids 0..$nodeCount-1
// value.order and value.levels are 4D.Blob of little-endian Int32
Function sortBlob($edges : Blob; $nodeCount : Variant; $options : Object)->$result : Object
	var $folder : 4D.Folder
	var $input; $output; $levels : 4D.File
	If ((Value type($nodeCount)#Is real) & (Value type($nodeCount)#Is longint))
		return This._fail("invalid_argument"; "nodeCount must be numeric")
	End if
	If (($nodeCount<0) | (BLOB size($edges)<0))
		return This._fail("invalid_argument"; "edges Blob and a nodeCount >= 0 are required")
	End if
	$folder:=This._scratch()
	$input:=$folder.file("edges.bin")
	$output:=$folder.file("order.bin")
	$levels:=$folder.file("levels.bin")
	$input.setContent($edges)
	$result:=This._run(New collection("sort"; "--format"; "int32"; "--input"; $input; "--output"; $output; "--levels"; $levels; "--nodes"; String($nodeCount)); $options)
	If ($result.ok)
		If ($result.value.acyclic)
			$result.value.order:=$output.getContent()
			$result.value.levels:=$levels.getContent()
		Else
			This._cycle($result; $output.getContent())
		End if
	End if
	$folder.delete(Delete with contents)

Function _run($arguments : Collection; $options : Object)->$result : Object
	If ($options#Null)
		If ($options.threads#Null)
			$arguments.push("--threads"; String($options.threads))
		End if
	End if
	$result:=This._reply(This._cli.execute($arguments))

Function _reply($result : Object)->$reply : Object
	var $payload : Variant
	var $previous : Text
	var $parseErrors : Collection
	var CLI_LastErrors : Collection
	If (Not($result.ok))
		return $result
	End if
	$previous:=Method called on error(ek local)
	CLI_LastErrors:=Null
	ON ERR CALL("_CaptureError"; ek local)
	$payload:=JSON Parse($result.stdout)
	ON ERR CALL($previous; ek local)
	$parseErrors:=CLI_LastErrors
	CLI_LastErrors:=Null
	If ($parseErrors#Null)
		$result.ok:=False
		$result.error:=New object("code"; "invalid_protocol"; "message"; "CLI response must be a JSON object")
		return $result
	End if
	If (Value type($payload)#Is object)
		$result.ok:=False
		$result.error:=New object("code"; "invalid_protocol"; "message"; "CLI response must be a JSON object")
		return $result
	End if
	If ((Value type($payload.protocol)#Is real) & (Value type($payload.protocol)#Is longint))
		$result.ok:=False
		$result.error:=New object("code"; "invalid_protocol"; "message"; "Unsupported CLI protocol version")
		return $result
	End if
	If ($payload.protocol#1)
		$result.ok:=False
		$result.error:=New object("code"; "invalid_protocol"; "message"; "Unsupported CLI protocol version")
		return $result
	End if
	$result.value:=$payload
	$reply:=$result

// $cycle: Collection of ids, or 4D.Blob of Int32 (sortBlob)
Function _cycle($result : Object; $cycle : Variant)
	$result.ok:=False
	$result.error:=New object("code"; "cycle_detected"; "message"; "The graph is not acyclic"; "cycle"; $cycle)

Function _fail($code : Text; $message : Text)->$result : Object
	$result:=New object("ok"; False; "error"; New object("code"; $code; "message"; $message))

Function _scratch()->$folder : 4D.Folder
	$folder:=Folder(Temporary folder; fk platform path).folder("toposort-"+Generate UUID)
	$folder.create()
