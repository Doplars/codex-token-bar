$ErrorActionPreference = "Stop"
$exe = Join-Path $PSScriptRoot 'CodexComposerMeter.exe'
$folder = New-Item -ItemType Directory (Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid()))
$log = Join-Path $folder.FullName 'test.jsonl'
$out = Join-Path $folder.FullName 'result.json'
function Add-Event($Payload) {
    @{type='event_msg'; payload=$Payload} | ConvertTo-Json -Depth 8 -Compress | Add-Content $log -Encoding utf8
}
function Add-Usage($i,$o,$c,$ctx) {
    Add-Event @{type='token_count'; info=@{total_token_usage=@{input_tokens=$i;output_tokens=$o;cached_input_tokens=$c;total_tokens=$i+$o};last_token_usage=@{total_tokens=$ctx};model_context_window=10000}}
}
try {
    Add-Event @{type='task_started'; turn_id='a'}
    Add-Usage 100 20 50 120
    Add-Event @{type='task_complete'; turn_id='a'}
    Add-Event @{type='task_started'; turn_id='b'}
    Add-Usage 250 40 140 170
    Add-Usage 250 40 140 170
    Add-Event @{type='item_completed';turn_id='b';item=@{type='CommandExecution'};started_at_ms=1000;completed_at_ms=121000}
    Add-Usage 390 70 210 170
    Add-Event @{type='item_completed';turn_id='b';item=@{type='AgentMessage'};started_at_ms=125000;completed_at_ms=127000;content_token_count=30}
    Add-Event @{type='item_completed';turn_id='b';item=@{type='AgentMessage'};started_at_ms=127100;completed_at_ms=127200;content_token_count=2}
    Add-Event @{type='task_complete';turn_id='b'}
    [IO.File]::AppendAllText($log,'{"type":"unfinished')
    $argsForExe = '--inspect "{0}" "{1}"' -f $log,$out
    $p=Start-Process $exe -ArgumentList $argsForExe -Wait -PassThru -WindowStyle Hidden
    if ($p.ExitCode) { throw "inspect exit $($p.ExitCode)" }
    $r=Get-Content $out -Raw | ConvertFrom-Json
    if ($r.turns -ne 2 -or $r.total -ne 460 -or $r.context -ne 170 -or $r.last.input -ne 290 -or $r.last.output -ne 50 -or $r.last.cache -ne 160 -or $r.last.speed -ne 15 -or !$r.last.complete) {throw "unexpected usage: $($r|ConvertTo-Json -Compress)"}
    "PASS: two turns, multiple requests, repeated snapshot, split record, cache, context and output timing with a 120-second tool wait."
} finally {
    foreach($file in @($log,$out)){if(Test-Path -LiteralPath $file){Remove-Item -LiteralPath $file}}
    [IO.Directory]::Delete($folder.FullName)
}

