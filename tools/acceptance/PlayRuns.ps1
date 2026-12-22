# Starting, driving and stopping --play from a script, for Run-Acceptance.ps1 and
# Compare-Play.ps1. Dot-source it. It uses the script's own variables: $headless
# and $mcp (the programs), $project (the folder hocket-mcp starts in), $tokenFile,
# $recoveryFolder, $ourCopies (Get-RecoveryCopies' pattern for the run's project)
# and $utf8.

# The recovery copies (SPEC §4.5) of projects whose folder is -like $Like, by the project
# each copy's .hocket\recovery.json names: Place (its project's place in the recovery
# folder), Copy (the copy's folder) and Project.
function Get-RecoveryCopies ([string] $Like) {
    if (-not (Test-Path $recoveryFolder)) { return }

    foreach ($place in Get-ChildItem -LiteralPath $recoveryFolder -Directory) {
        foreach ($copy in Get-ChildItem -LiteralPath $place.FullName -Directory | Where-Object { $_.Name -match '^\d+$' }) {
            $info = Join-Path $copy.FullName '.hocket\recovery.json'
            if (-not (Test-Path -LiteralPath $info)) { continue }
            try { $project = ([IO.File]::ReadAllText($info) | ConvertFrom-Json).project } catch { continue }
            if ($project -like $Like) { [pscustomobject] @{ Place = $place.FullName; Copy = $copy.FullName; Project = $project } }
        }
    }
}

function Test-HocketRunning {
    if (-not (Test-Path $tokenFile)) { return $false }
    try {
        $info = Get-Content $tokenFile -Raw | ConvertFrom-Json
        return $null -ne (Get-Process -Id $info.pid -ErrorAction SilentlyContinue)
    }
    catch { return $false }
}

# --play with these arguments, through cmd, with a console of its own and no window, so
# Ctrl+C can reach it, and its output in $Log, or with $ErrorLog, its stderr there. $First is
# a command to run before it. Returns the cmd.exe, whose exit code is --play's.
function Start-Play ([string] $Arguments, [string] $Log, [string] $ErrorLog, [string] $First) {
    $errors = if ($ErrorLog) { "2> `"$ErrorLog`"" } else { '2>&1' }
    $info = New-Object Diagnostics.ProcessStartInfo 'cmd.exe', "/c `"$(if ($First) { "$First & " })`"$headless`" $Arguments > `"$Log`" $errors`""
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    return [Diagnostics.Process]::Start($info)
}

# Whether --play reached its loop, serving the API, within 30 s.
function Wait-Looping ($Process, [string] $Log) {
    $deadline = (Get-Date).AddSeconds(30)

    while (-not $Process.HasExited -and (Get-Date) -lt $deadline) {
        if ((Test-Path $Log) -and (Select-String -Path $Log -Pattern 'on a loop' -Quiet) -and (Test-Path $tokenFile)) { return $true }
        Start-Sleep -Milliseconds 200
    }

    return $false
}

# Ends the hocket-headless that $Process (the cmd.exe running it) runs, at once, as a crash
# would: no Ctrl+C, and nothing of its own cleaned up. Returns its process ID, or $null if
# none was running.
function Stop-PlayOutright ($Process) {
    $running = Get-CimInstance Win32_Process -Filter "ParentProcessId = $($Process.Id)" | Where-Object { $_.Name -eq 'hocket-headless.exe' } | Select-Object -First 1
    if (-not $running) { return $null }

    Stop-Process -Id $running.ProcessId -Force
    $Process.WaitForExit(10000) | Out-Null
    return $running.ProcessId
}

# Stops --play with Ctrl+C, as a person would, and waits for it: 'ctrl-c'; 'killed' if it
# hadn't stopped 15 s later; or 'already-exited' if it had stopped before.
function Stop-Play ($Process) {
    if ($Process.HasExited) { return 'already-exited' }

    $ctrlC = Start-Process powershell -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $PSScriptRoot 'Send-CtrlC.ps1'), $Process.Id `
                                       -WindowStyle Hidden -Wait -PassThru

    if ($Process.WaitForExit(15000)) {
        $Process.WaitForExit()
        return 'ctrl-c'
    }

    Write-Host "Send-CtrlC's exit code was $($ctrlC.ExitCode)"
    Stop-PlayOutright $Process | Out-Null
    if (-not $Process.HasExited) { $Process.Kill() }
    $Process.WaitForExit()
    return 'killed'
}

# hocket-mcp, started in the project folder as Claude Code starts it in its session's
# folder, and initialized. Returns the reply to initialize.
function Start-Bridge {
    $info = New-Object Diagnostics.ProcessStartInfo $mcp
    $info.UseShellExecute = $false
    $info.WorkingDirectory = $project
    $info.RedirectStandardInput = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.StandardOutputEncoding = $utf8
    $script:bridge = [Diagnostics.Process]::Start($info)
    $script:bridgeErrors = $script:bridge.StandardError.ReadToEndAsync()
    $script:stdin = New-Object IO.StreamWriter($script:bridge.StandardInput.BaseStream, $utf8)
    $script:stdin.NewLine = "`n"
    $script:requestId = 0
    return Send-Request 'initialize' @{ protocolVersion = '2025-11-25'; capabilities = @{}; clientInfo = @{ name = 'claude-code'; version = 'acceptance' } }
}

# Closes hocket-mcp's stdin, as Claude Code does, keeping what it wrote to stderr in
# $ErrorLog. Whether it then exited by itself, with 0.
function Stop-Bridge ([string] $ErrorLog) {
    $script:stdin.Close()
    $exited = $script:bridge.WaitForExit(10000)
    if (-not $exited) { $script:bridge.Kill() }
    [IO.File]::WriteAllText($ErrorLog, $script:bridgeErrors.Result, $utf8)
    return $exited -and $script:bridge.ExitCode -eq 0
}

function Send-Request ([string] $Method, $Params) {
    $script:requestId++
    $stdin.WriteLine((@{ jsonrpc = '2.0'; id = $script:requestId; method = $Method; params = $Params } | ConvertTo-Json -Depth 10 -Compress))
    $stdin.Flush()
    return $bridge.StandardOutput.ReadLine() | ConvertFrom-Json
}

function Invoke-Tool ([string] $Tool, $Arguments = @{}) {
    $reply = Send-Request 'tools/call' @{ name = $Tool; arguments = $Arguments }
    return [pscustomobject] @{
        IsError = [bool] $reply.result.isError
        Text = (@($reply.result.content | ForEach-Object { $_.text }) -join "`n")
        Blocks = @($reply.result.content | ForEach-Object { $_.text })
    }
}

# This run's recovery copy, once it's there, within 8 s: its Copy folder, and Seconds
# waited. $null if none came.
function Wait-RecoveryCopy {
    $waited = [Diagnostics.Stopwatch]::StartNew()

    while ($waited.Elapsed.TotalSeconds -lt 8) {
        $copies = @(Get-RecoveryCopies $ourCopies)
        if ($copies.Count -gt 0) { return [pscustomobject] @{ Copy = $copies[0].Copy; Seconds = [math]::Round($waited.Elapsed.TotalSeconds, 1) } }
        Start-Sleep -Milliseconds 100
    }

    return $null
}

# Types keys into --play's console, as if pressed there. Send-Keys.ps1's exit code: 0 when typed.
function Send-Keys ($Process, [string] $Keys) {
    $typed = Start-Process powershell -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $PSScriptRoot 'Send-Keys.ps1'), $Process.Id, $Keys `
                                       -WindowStyle Hidden -Wait -PassThru
    return $typed.ExitCode
}

# How many lines of $Log (one log or several) match $Pattern.
function Measure-LogLines ([string[]] $Log, [string] $Pattern) {
    return @(Select-String -Path $Log -Pattern $Pattern -ErrorAction SilentlyContinue).Count
}

# The first line of $Log matching $Pattern after the $Before already there, within 5 s; $null if none came.
function Wait-NewLogLine ([string[]] $Log, [string] $Pattern, [int] $Before) {
    $deadline = (Get-Date).AddSeconds(5)

    while ((Get-Date) -lt $deadline) {
        $lines = @(Select-String -Path $Log -Pattern $Pattern -ErrorAction SilentlyContinue)
        if ($lines.Count -gt $Before) { return $lines[$Before].Line }
        Start-Sleep -Milliseconds 100
    }

    return $null
}
