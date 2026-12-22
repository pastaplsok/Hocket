<#
.SYNOPSIS
Records what a hocket-headless --play does in a set of silent runs, and compares two
records, to show that a change to the code behind it changed nothing (Milestone 2, step 1).

.DESCRIPTION
Record the program from before a change and the one after, then compare:
  Compare-Play.ps1 -Program scratch\baseline\hocket-headless.exe -Record scratch\before -Driver "Windows Audio" -Device "..."
  Compare-Play.ps1 -Record scratch\after -Driver "Windows Audio" -Device "..."
  Compare-Play.ps1 -Compare scratch\before, scratch\after

A record has, for each scenario: --play's output, twice (stdout and stderr in one file, for
their order, and in two, to tell them apart); its exit code; hocket-mcp's answers; and the text
of every file left in the project's folder, its recovery copy and its settings folder.
Hide-PlayDetails (AcceptanceChecks.ps1) lists what can't be compared, times mostly; the
comparison shows those lines of both records too, and hides nothing else. A scenario that
doesn't come out the same twice running with one program is left out of this script, and
listed in PROGRESS.md: it isn't forgiven here.

Every clip played is empty, so it's silent, and each run starts with a settings folder of its
own, a copy of the person's. Run it from PowerShell: a --play started from Git Bash is never
told of Ctrl+C.
hocket-mcp is the build's, so the program recorded must have the same API build.

.PARAMETER Record
The folder to record into: new, or empty.

.PARAMETER Program
The hocket-headless.exe to record, its kits folder beside it. Default: the Release build's.

.PARAMETER Driver
The device every run plays on, named as --play takes it, with -Device. Needed to record.

.PARAMETER WontOpenDevice
A device that's listed but won't open, on -WontOpenDriver, for the scenario of one. Skipped
without it. On Lee's laptop: "Windows Audio" and "Speakers (Realtek(R) Audio)".

.PARAMETER PersonSettings
Use the person's own Settings.xml, for a program from before --settings-folder. It's copied
first and put back at the end, byte for byte.

.PARAMETER Compare
Two records' folders, the one before first. Exits with 1 if they differ.
#>
param(
    [string] $Record,
    [string] $Program,
    [string] $Driver,
    [string] $Device,
    [string] $WontOpenDriver,
    [string] $WontOpenDevice,
    [switch] $PersonSettings,
    [string[]] $Compare
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
. (Join-Path $PSScriptRoot 'AcceptanceChecks.ps1')
. (Join-Path $PSScriptRoot 'PlayRuns.ps1')

if ($Compare) {
    if ($Compare.Count -ne 2) { throw '-Compare takes two records: -Compare before, after' }
    $results = @(Compare-PlayRecords $Compare[0] $Compare[1])
    $results | ForEach-Object { Write-Host "[$($_.Result)] $($_.Check)$(if ($_.Detail) { ": $($_.Detail)" })" }
    exit $(if (@($results | Where-Object { $_.Result -eq 'FAIL' }).Count -eq 0) { 0 } else { 1 })
}

if (-not $Record -or -not $Driver -or -not $Device) { throw 'to record: -Record <folder> -Driver <type> -Device <name>; to compare: -Compare <before>, <after>' }

$headless = if ($Program) { (Resolve-Path $Program).Path } else { Join-Path $repo 'build\vs2026\src\app\hocket_headless_artefacts\Release\hocket-headless.exe' }
$mcp = Join-Path $repo 'build\vs2026\src\mcp\Release\hocket-mcp.exe'
$tokenFile = Join-Path $env:LOCALAPPDATA 'Hocket\api.json'
$lockFile = Join-Path $env:LOCALAPPDATA 'Hocket\api.lock'
$recoveryFolder = Join-Path $env:LOCALAPPDATA 'Hocket\Recovery'
$personFile = Join-Path $env:APPDATA 'Hocket\Settings.xml'
$utf8 = New-Object System.Text.UTF8Encoding($false)

foreach ($needed in $headless, $mcp) { if (-not (Test-Path $needed)) { throw "$needed isn't there" } }
if (Test-HocketRunning) { throw "a Hocket is already running (see $tokenFile); stop it first" }
if ((Test-Path $Record) -and @(Get-ChildItem $Record -Force).Count -gt 0) { throw "$Record isn't empty" }
New-Item -ItemType Directory -Force -Path $Record | Out-Null
$Record = (Resolve-Path $Record).Path

# The same paths every time, since messages name them and the recovery copy's folder is
# named for a hash of the project's. Only this script uses the folder.
$work = Join-Path ([IO.Path]::GetTempPath()) 'hocket-compare-play'
$project = Join-Path $work 'song'
$settings = Join-Path $work 'settings'
$clipFile = Join-Path $project 'clips\bass.notes'
$projectFile = Join-Path $project 'project.json'
$keptAside = Join-Path $work 'crashed'
$ourCopies = $project
New-Item -ItemType Directory -Force -Path $work | Out-Null

function Remove-Ours ([string] $Folder) { if (Test-Path -LiteralPath $Folder) { Remove-Item -Recurse -Force -LiteralPath $Folder } }

# The project afresh: the demo with an empty clip, a drums track on the bundled kit, and one
# whose kit isn't installed.
function Reset-Project {
    Get-RecoveryCopies $ourCopies | ForEach-Object { Remove-Ours $_.Place }
    Remove-Ours $project
    Remove-Ours $settings
    Copy-Item -Recurse (Join-Path $repo 'examples\m0-demo') $project
    Remove-Ours (Join-Path $project '.hocket')
    if (-not $PersonSettings) { New-SettingsFolder $settings $personFile }

    $song = [IO.File]::ReadAllText($projectFile).Replace("`r`n", "`n")
    $ending = "    }`n  ]`n}`n"
    if (-not $song.EndsWith($ending)) { throw "examples\m0-demo\project.json doesn't end the way this script expects" }

    $tracks = foreach ($kit in 'electronic', 'not-installed') {
        "    },`n    {`n      `"id`": `"trk-$kit`",`n      `"name`": `"$kit`",`n      `"type`": `"drums`",`n      `"volume`": `"0dB`",`n      `"pan`": `"C`",`n" +
        "      `"mute`": false,`n      `"solo`": false,`n      `"devices`": [`n        {`n          `"id`": `"dev-$kit`",`n          `"type`": `"hocket:drum-sampler`",`n" +
        "          `"kit`": `"$kit`"`n        }`n      ],`n      `"drumMap`": {},`n      `"clips`": []`n"
    }

    [IO.File]::WriteAllText($projectFile, $song.Substring(0, $song.Length - $ending.Length) + ($tracks -join '') + $ending, $utf8)
    [IO.File]::WriteAllText($clipFile, "@length 2bars`n", $utf8)
    # A fixed date, so a kept save's folder is named for it, and "newer than the files" is always so.
    Get-ChildItem $project -Recurse -File | ForEach-Object { $_.LastWriteTime = [datetime] '2026-12-01T12:00:00' }
}

# The project and its recovery copy as the killed run left them.
function Restore-Crashed {
    Reset-Project
    Remove-Ours $project
    Copy-Item -Recurse (Join-Path $keptAside 'song') $project
    Copy-Item -Recurse (Join-Path $keptAside 'recovery') $script:crashedPlace
}

$apart = $false # stdout and stderr in two files, or in one
$logs = @()
$play = $null
$replies = $null

function Start-Recorded ([string] $Options, [string] $First) {
    $script:logs = @(if ($apart) { (Join-Path $out 'stdout.txt'), (Join-Path $out 'stderr.txt') } else { Join-Path $out 'together.txt' })
    $arguments = "--play `"$project`" --user Lee $Options"
    if (-not $PersonSettings) { $arguments += " --settings-folder `"$settings`"" }
    $script:play = Start-Play $arguments $logs[0] $(if ($apart) { $logs[1] }) $First
}

function Wait-Playing { if (-not (Wait-Looping $play $logs[0])) { throw "--play didn't start; see $($logs[0])" } }

# A tool's answer, kept with the record. Not the overview's transport and output lines, which
# say where the playhead is and for how long it has played.
function Send-Tool ([string] $Tool, $Arguments = @{}) {
    $answer = (Invoke-Tool $Tool $Arguments).Text
    $kept = (($answer -split "`n") | Where-Object { $_ -notmatch '^(Transport|Output)' }) -join "`n"
    [IO.File]::AppendAllText($replies, "$Tool`n$kept`n`n", $utf8)
}

function Set-Clip ([string] $Comment) { Send-Tool 'write_clip' @{ clip_id = 'clp-bass'; notes = "# $Comment`n@length 2bars`n" } }

# Waits until --play has printed a line like this, once more than before $Do.
function Wait-Said ([string] $Pattern, [scriptblock] $Do) {
    $before = Measure-LogLines $logs $Pattern
    & $Do
    if ($null -eq (Wait-NewLogLine $logs $Pattern $before)) { throw "--play never said '$Pattern'; see $($logs[0])" }
}

$opens = "--driver `"$Driver`" --device `"$Device`""

# Each: what to set up, do and wait for. They run in this order, once for each way of logging;
# $play is the --play whose exit code and files are kept.
$scenarios = [ordered] @{
    # Opening no device.
    'files that don''t load' = {
        [IO.File]::WriteAllText($projectFile, "{`n  `"format`": `"hocket-project`",`n}`n", $utf8)
        Start-Recorded $opens
    }
    '--recover with no recovery copy' = { Start-Recorded "$opens --recover" }
    'a save that can''t be finished' = {
        New-Item -ItemType Directory -Path (Join-Path $project '.hocket') | Out-Null
        [IO.File]::WriteAllText((Join-Path $project '.hocket\saving.json'), "not a marker`n", $utf8)
        Start-Recorded $opens
    }
    'the lock held' = {
        $held = [IO.File]::Open($lockFile, 'OpenOrCreate', 'ReadWrite', 'None')
        try { Start-Recorded $opens; $play.WaitForExit(20000) | Out-Null } finally { $held.Dispose() }
    }
    'a device that isn''t there' = { Start-Recorded "--driver `"$Driver`" --device `"No Such Output`"" }
    'a device that won''t open' = {
        Start-Recorded "--driver `"$WontOpenDriver`" --device `"$WontOpenDevice`""
        if (-not $play.WaitForExit(20000)) { throw "$WontOpenDevice opened after all: give -WontOpenDevice one that won't, or leave it out" }
    }

    # Playing, silently.
    'a session' = {
        Start-Recorded "$opens --watch"
        Wait-Playing
        $second = Join-Path $out 'second-play.txt'
        (Start-Play "--play `"$project`" $opens" $second).WaitForExit(20000) | Out-Null

        Start-Bridge | Out-Null
        Send-Tool 'get_project_overview'
        Set-Clip 'Claude''s change'
        Send-Tool 'undo'
        Send-Tool 'begin_transaction' @{ name = 'a bridge' }
        Set-Clip 'half a bridge'
        Wait-Said '^API: .*disconnected' { Stop-Bridge (Join-Path $work 'mcp.log') | Out-Null }

        Wait-Said '^clips/bass\.notes: ' { [IO.File]::WriteAllText($clipFile, "# saved by hand`n@length 2bars`n", $utf8) }
        Wait-Said '^project\.json: ' { [IO.File]::WriteAllText($projectFile, "not a project`n", $utf8) }
        Start-Bridge | Out-Null
        Set-Clip 'to be saved'
        Wait-Said '^Press O to save over' { Send-Keys $play 's' | Out-Null }
        Start-Sleep -Milliseconds 1200 # an O sooner than a second after the refusal is taken for typing
        Wait-Said '^Saved: ' { Send-Keys $play 'o' | Out-Null }
        Send-Tool 'history'
        Send-Tool 'list_saves'
        Wait-Said '^API: .*disconnected' { Stop-Bridge (Join-Path $work 'mcp.log') | Out-Null }
        Stop-Play $play | Out-Null
    }
    'Ctrl+C while the kit loads' = {
        # The sender has to be watching first, so --play starts about 2 s later.
        Start-Recorded $opens 'ping -n 3 127.0.0.1 > nul'
        Start-Process powershell -WindowStyle Hidden -Wait -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', `
            "`"$(Join-Path $PSScriptRoot 'Send-CtrlC.ps1')`"", $play.Id, '-Log', "`"$($logs[0])`"", '-WhenLogSays', '"^Loading kit"'
    }
    'killed with a change unsaved' = {
        Start-Recorded $opens
        Wait-Playing
        Start-Bridge | Out-Null
        Set-Clip 'the change a crash would lose'
        if (-not (Wait-RecoveryCopy)) { throw 'no recovery copy was written' }
        Stop-PlayOutright $play | Out-Null
        Stop-Bridge (Join-Path $work 'mcp.log') | Out-Null

        Remove-Ours $keptAside
        New-Item -ItemType Directory -Path $keptAside | Out-Null
        $script:crashedPlace = @(Get-RecoveryCopies $ourCopies)[0].Place
        Copy-Item -Recurse $project (Join-Path $keptAside 'song')
        Copy-Item -Recurse $crashedPlace (Join-Path $keptAside 'recovery')
    }
    'a recovery copy, and no choice' = { Restore-Crashed; Start-Recorded $opens }
    '--recover, undone' = {
        Restore-Crashed
        Start-Recorded "$opens --recover"
        Wait-Playing
        Start-Bridge | Out-Null
        Wait-Said '^The recovered changes aren''t in the project any more' { Send-Tool 'undo' @{ force = $true } }
        Wait-Said '^API: .*disconnected' { Stop-Bridge (Join-Path $work 'mcp.log') | Out-Null }
        Stop-Play $play | Out-Null
    }
    '--discard-recovery, then a change left unsaved' = {
        Restore-Crashed
        Start-Recorded "$opens --discard-recovery"
        Wait-Playing
        Start-Bridge | Out-Null
        Set-Clip 'unsaved at the end'
        Wait-Said '^API: .*disconnected' { Stop-Bridge (Join-Path $work 'mcp.log') | Out-Null }
        Stop-Play $play | Out-Null
    }
    '--recover when the files don''t load, and a save''s leftovers' = {
        Restore-Crashed
        [IO.File]::WriteAllText($projectFile, "not a project`n", $utf8)
        [IO.File]::WriteAllText("$clipFile.hocket-saving", "# left by a save`n@length 2bars`n", $utf8)
        Start-Recorded "$opens --recover"
        Wait-Playing
        Stop-Play $play | Out-Null
    }
}

# Every file under $Folder with its text, by relative path.
function Get-FolderText ([string] $Name, [string] $Folder) {
    if (-not (Test-Path -LiteralPath $Folder)) { return "$Name isn't there`n" }

    foreach ($file in Get-ChildItem -LiteralPath $Folder -Recurse -File -Force | Sort-Object FullName) {
        "== $Name\$($file.FullName.Substring($Folder.Length + 1))`n$([IO.File]::ReadAllText($file.FullName))`n"
    }
}

$settingsBefore = Get-FileState $personFile
$personCopy = Join-Path $Record 'the-persons-Settings.xml'
if ($PersonSettings -and $settingsBefore -ne 'none') { Copy-Item -LiteralPath $personFile $personCopy }
$timer = [Diagnostics.Stopwatch]::StartNew()

try {
    foreach ($way in 'together', 'apart') {
        $apart = $way -eq 'apart'

        foreach ($name in $scenarios.Keys) {
            if ($name -eq 'a device that won''t open' -and -not $WontOpenDevice) { if (-not $apart) { Write-Host "skipped: $name (no -WontOpenDevice)" }; continue }

            $out = Join-Path (Join-Path $Record $way) $name
            New-Item -ItemType Directory -Path $out | Out-Null
            $replies = Join-Path $out 'replies.txt'
            Reset-Project

            try {
                & $scenarios[$name]
                if (-not $play.WaitForExit(20000)) { throw "--play was still running after 20 s" }
            }
            finally {
                if ($bridge -and -not $bridge.HasExited) { Stop-Bridge (Join-Path $work 'mcp.log') | Out-Null }
                if ($play -and -not $play.HasExited) { Stop-Play $play | Out-Null }
            }

            $places = @(Get-RecoveryCopies $ourCopies | Select-Object -ExpandProperty Place -Unique)
            $left = @("exit code $($play.ExitCode)`ntoken file: $(Test-Path $tokenFile)`n") + (Get-FolderText 'song' $project) +
                    $(if ($places) { Get-FolderText 'recovery' $places[0] } else { "no recovery copy`n" }) +
                    $(if ($PersonSettings) { '' } else { Get-FolderText 'settings' $settings })
            [IO.File]::WriteAllText((Join-Path $out 'left.txt'), ($left -join ''), $utf8)
            Write-Host "recorded, ${way}: $name"
        }
    }
}
finally {
    Get-RecoveryCopies $ourCopies | ForEach-Object { Remove-Ours $_.Place }

    if ($PersonSettings) {
        if ($settingsBefore -ne 'none') { Copy-Item -Force -LiteralPath $personCopy $personFile } else { Remove-Item -LiteralPath $personFile -ErrorAction SilentlyContinue }
    }

    if ((Get-FileState $personFile) -cne $settingsBefore) { Write-Warning "$personFile isn't as it was; the copy is $personCopy" }
}

Write-Host "Recorded in $Record, in $([math]::Round($timer.Elapsed.TotalSeconds)) s, playing $headless"
