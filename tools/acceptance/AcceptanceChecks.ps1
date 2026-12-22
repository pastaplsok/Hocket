# What Run-Acceptance.ps1 makes of the runs it starts, kept apart so tests can
# check it (tests/acceptance). Dot-source it: . (Join-Path $PSScriptRoot 'AcceptanceChecks.ps1')

function New-Result ([string] $Check, [string] $Result, [string] $Detail) {
    [pscustomobject] @{ Check = $Check; Result = $Result; Detail = $Detail }
}

function New-Check ([string] $Check, [bool] $Passed, [string] $Detail) {
    New-Result $Check $(if ($Passed) { 'PASS' } else { 'FAIL' }) $Detail
}

<#
.SYNOPSIS
Makes $Folder a settings folder for --play's --settings-folder, starting as a
copy of the person's Settings.xml ($Person), so a run opens the device they used
last, or asks the one it names for their rate and size, and never saves over
theirs. Without one, --play starts as on a machine that never ran it.
#>
function New-SettingsFolder ([string] $Folder, [string] $Person) {
    New-Item -ItemType Directory -Path $Folder | Out-Null
    if (Test-Path -LiteralPath $Person) { Copy-Item -LiteralPath $Person (Join-Path $Folder 'Settings.xml') }
}

<#
.SYNOPSIS
A file's bytes as a hash, or 'none' if it isn't there.
#>
function Get-FileState ([string] $File) {
    if (Test-Path -LiteralPath $File) { (Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash } else { 'none' }
}

<#
.SYNOPSIS
Whether a run left the person's Settings.xml as it was: $Before and $After are
Get-FileState's. $OwnUsed says whether --play used the run's own folder, going by
the Temporary folder Tracktion makes in the one it uses: Settings.xml itself is
only written when something in it changes. If it didn't, an unchanged file proves
nothing, so that's a failure.
#>
function Get-SettingsUntouchedResult ([string] $Before, [string] $After, [bool] $OwnUsed) {
    $check = "The person's Settings.xml is as it was, --play's own kept in the run's folder"

    if ($Before -cne $After) { New-Check $check $false 'it changed during the run' }
    elseif (-not $OwnUsed) { New-Check $check $false "--play didn't use the run's own settings folder" }
    else { New-Check $check $true $(if ($Before -eq 'none') { 'there was none, and there still is none' } else { 'byte for byte' }) }
}

<#
.SYNOPSIS
What Compare-Play.ps1 takes out of a record before comparing: everything that
can't be the same twice, and nothing else.
#>
function Hide-PlayDetails ([string] $Text) {
    $Text = $Text -replace '\d{4}-\d\d-\d\d[T ]\d\d[:-]\d\d(:\d\d)?Z?', '<time>'                       # times of day: messages, save.json, kept saves' folders
    $Text = $Text -creplace '(?m)^(Loaded kits? .*) in \d+ ms(\r?)$', '$1 in <n> ms$2'                    # how long the kits took
    $Text = $Text -creplace '(?m)^(stopped; .*); ran [^;\r\n]*(\r?)$', '$1; ran <time>$2'                # how long it ran
    $Text = $Text -creplace '(no audio callback took longer than its block|\d+ audio callbacks? took longer than (its|their) block)', '<late callbacks>'
    $Text = $Text -creplace '\bprocess \d+\b', 'process <n>'                                            # another Hocket's process ID
    return $Text -creplace '\b[0-9a-f]{32}\b', '<id>'                                                    # random IDs: the project's (.hocket\id), and hocket-mcp's session
}

<#
.SYNOPSIS
Two of Compare-Play.ps1's records, compared: a result for each run recorded, with
the first line that differs; then, as notes, what was hidden of how it ran.
#>
function Compare-PlayRecords ([string] $Before, [string] $After) {
    $read = {
        param([string] $Record)
        $files = @{}
        $root = (Resolve-Path -LiteralPath $Record).Path
        Get-ChildItem -LiteralPath $root -Recurse -File -Filter '*.txt' | ForEach-Object { $files[$_.FullName.Substring($root.Length + 1)] = [IO.File]::ReadAllText($_.FullName) }
        $files
    }
    $old = & $read $Before
    $new = & $read $After
    $names = @(@($old.Keys) + @($new.Keys) | Sort-Object -Unique)

    if ($old.Count -eq 0) { New-Check 'The records compared' $false "$Before holds no record"; return }

    foreach ($run in $names | Group-Object { Split-Path $_ }) {
        $difference = $null

        foreach ($name in $run.Group) {
            $file = Split-Path $name -Leaf
            if ($null -eq $old[$name]) { $difference = "$file is only in the record after"; break }
            if ($null -eq $new[$name]) { $difference = "$file is only in the record before"; break }

            $was = Hide-PlayDetails $old[$name]
            $is = Hide-PlayDetails $new[$name]
            if ($was -ceq $is) { continue }

            $wasLines = $was -split "`n"
            $isLines = $is -split "`n"
            $at = 0
            while ($at -lt $wasLines.Count -and $at -lt $isLines.Count -and $wasLines[$at] -ceq $isLines[$at]) { $at++ }
            $difference = "$file, line $($at + 1): before '$($wasLines[$at])', after '$($isLines[$at])'"
            break
        }

        New-Check $run.Name ($null -eq $difference) $difference

        foreach ($name in $run.Group | Where-Object { $_ -like '*together.txt' -and $null -ne $old[$_] -and $null -ne $new[$_] }) {
            $shown = foreach ($text in $old[$name], $new[$name]) { @($text -split "`r?`n" | Where-Object { $_ -cmatch '^(Loaded kits? |stopped; )' }) -join ' / ' }
            if ($shown[0] -cne $shown[1]) { New-Result $run.Name 'NOTE' "before: $($shown[0]); after: $($shown[1])" }
        }
    }
}

<#
.SYNOPSIS
The results for the end of a --play run: whether it stopped cleanly, and its xruns.

.PARAMETER PlayLog
--play's output.

.PARAMETER HowItEnded
'ctrl-c' (it stopped after Ctrl+C), 'killed' (it didn't, so it was killed), or
'already-exited' (it had stopped before Ctrl+C was sent).

.PARAMETER ExitCode
--play's exit code.

.PARAMETER TokenFileLeft
Whether the API's token file was still there afterwards.
#>
function Get-StopResults ([string] $PlayLog, [string] $HowItEnded, [int] $ExitCode, [bool] $TokenFileLeft) {
    $check = '--play stops cleanly on Ctrl+C'

    # A crash on the way out can lose the buffered output, "stopped" line and
    # all, so the exit code is checked too, and a missing line is a failure.
    if ($HowItEnded -eq 'killed') {
        New-Check $check $false "it didn't stop within 15 s of Ctrl+C, so it was killed"
        return
    }

    $stopped = if (Test-Path $PlayLog) { (Select-String -Path $PlayLog -Pattern '^stopped' | Select-Object -Last 1).Line } else { $null }
    # Crashes are NTSTATUS codes, which read better in hex: -1073741819 is 0xC0000005.
    $code = "$ExitCode$(if ($ExitCode -lt 0) { ' (0x{0:X8})' -f $ExitCode })"

    if ($HowItEnded -eq 'already-exited') {
        New-Check $check $false "it had already stopped before Ctrl+C was sent, with exit code $code; see $PlayLog"
    }
    elseif ($ExitCode -ne 0) {
        $after = if ($stopped) { " after '$stopped'" } else { ", and its log has no 'stopped' line" }
        New-Check $check $false "it exited with code $code$after; see $PlayLog"
    }
    elseif (-not $stopped) {
        New-Check $check $false "its log has no 'stopped' line, though it exited with code 0; see $PlayLog"
    }
    else {
        New-Check $check (-not $TokenFileLeft) "$stopped; token file removed: $(-not $TokenFileLeft)"
    }

    if (-not $stopped) {
        return
    }

    # "stopped; the driver reported 0 xruns, and no audio callback took longer than its block"
    if ($stopped -match 'the driver reported (\d+) xruns?') {
        New-Check 'No xruns' ([int] $Matches[1] -eq 0) $Matches[0]
    }
    else {
        New-Result 'Xruns' 'NOTE' "this driver doesn't report them; many don't, WASAPI, ASIO4ALL and FL Studio ASIO among them"
    }

    # JUCE's own count. Not a failure: one late callback needn't be heard, with a driver that buffers.
    if ($stopped -match '(no audio callback took longer than its block|\d+ audio callbacks? took longer than (its|their) block)') {
        New-Result 'Late audio callbacks' 'NOTE' $Matches[1]
    }

    # The master level's meter: what reached the device. The run's clip is empty, so it should be silent.
    if ($stopped -match '(the output was silent|peak output level \S+ dBFS)') {
        New-Result 'Peak output level' 'NOTE' $Matches[1]
    }

    # How long it played, from when playback first started: "; ran 20 min 31 s" at the end.
    if ($stopped -match '; ran (\d[^;]*)$') {
        New-Result 'Ran' 'NOTE' $Matches[1]
    }
}
<#
.SYNOPSIS
Whether a test run passed, and how many tests it ran, from CTest's or doctest's
output in $Log and the exit code. No tests run is a failure, whatever the exit
code: CTest exits with 0 when it finds none.
#>
function Get-TestRunResult ([string] $Check, [string] $Log, [int] $ExitCode) {
    $text = if (Test-Path $Log) { [IO.File]::ReadAllText($Log) } else { '' }

    # CTest: "100% tests passed, 0 tests failed out of 22"; doctest: "[doctest] test cases:  170 |  170 passed | 0 failed | 0 skipped"
    $ctest = [regex]::Matches($text, '(?m)^\d+% tests passed, \d+ tests failed out of (\d+)')
    $doctest = [regex]::Matches($text, '(?m)test cases:\s*(\d+)\s*\|[^\r\n]*')
    $found = if ($ctest.Count -gt 0) { $ctest[$ctest.Count - 1] } elseif ($doctest.Count -gt 0) { $doctest[$doctest.Count - 1] } else { $null }
    $count = if ($found) { [int] $found.Groups[1].Value } else { 0 }

    if ($count -eq 0) {
        New-Check $Check $false "no tests ran; see $Log"
        return
    }

    $summary = ($found.Value -replace '\s+', ' ').Trim()
    New-Check $Check ($ExitCode -eq 0) "$count tests ran; $summary; see $Log"
}

<#
.SYNOPSIS
Whether --play loaded $Kit before playing, from its log: a "Loaded kit" line
naming it, and nothing saying it couldn't be loaded or loading it found a problem.
#>
function Get-KitLoadResult ([string] $PlayLog, [string] $Kit) {
    $check = '--play loads the bundled kit before playing'
    $quoted = [regex]::Escape("'$Kit'")
    $lines = @(if (Test-Path $PlayLog) { Select-String -Path $PlayLog -CaseSensitive -Pattern "^(Loading kits? |Loaded kits? |Couldn't load kit |Note: kit )" | ForEach-Object { $_.Line } })
    $loaded = @($lines | Where-Object { $_ -cmatch "^Loaded kits? .*$quoted" })
    $problems = @($lines | Where-Object { $_ -cmatch "^(Couldn't load kit $quoted|Note: kit $quoted)" })

    if ($loaded.Count -eq 1 -and $problems.Count -eq 0) {
        New-Check $check $true $loaded[0]
    }
    else {
        New-Check $check $false $(if ($lines.Count -gt 0) { $lines -join '; ' } else { "nothing in $PlayLog says kit '$Kit' loaded" })
    }
}

<#
.SYNOPSIS
Whether two clip texts are the same: exactly, case and all. A text that's
missing ($null, as from a read that failed) is never the same as anything.
#>
function Test-SameText ($Expected, $Actual) {
    $null -ne $Expected -and $null -ne $Actual -and ([string] $Expected) -ceq ([string] $Actual)
}

<#
.SYNOPSIS
Whether the recovery copy was removed: $Written is the copy that was there (or
$null), and $GoneAfter how many seconds it took to go (or $null). With none
written, there was nothing to remove, so it proves nothing.
#>
function Get-RecoveryCopyRemovedResult ([string] $Check, $Written, $GoneAfter) {
    if ($null -eq $Written) {
        New-Check $Check $false 'no recovery copy was written, so there was none to remove'
        return
    }

    New-Check $Check ($null -ne $GoneAfter) $(if ($null -ne $GoneAfter) { "within $GoneAfter s" } else { 'still there after 3 s' })
}

<#
.SYNOPSIS
Whether --play ended leaving no recovery copy: $Written is a copy it wrote
earlier in the run (or $null), $Left the copies left. With none ever written,
none left proves nothing.
#>
function Get-NoRecoveryCopyLeftResult ([string] $Check, $Written, [object[]] $Left) {
    if ($null -eq $Written) {
        New-Check $Check $false 'no recovery copy was written in this run, so none left proves nothing'
        return
    }

    New-Check $Check (@($Left).Count -eq 0) $(if (@($Left).Count -gt 0) { [string] $Left[0] } else { '' })
}

<#
.SYNOPSIS
Whether --play is still playing, with audio reaching the device, from
get_project_overview's transport line: "Transport: playing ...", and nothing
after it saying the device has stopped asking for audio.
#>
function Get-StillPlayingResult ([string] $Check, [string] $Overview) {
    $line = @($Overview -split "`r?`n" | Where-Object { $_ -clike 'Transport: *' }) | Select-Object -First 1

    if (-not $line) {
        New-Check $Check $false "the overview has no transport line: $(($Overview -split "`r?`n")[0])"
        return
    }

    New-Check $Check ($line -clike 'Transport: playing *' -and $line -cnotlike "*audio isn't reaching the device*") $line
}

<#
.SYNOPSIS
read_clip's text, exactly as stored, through Run-Acceptance.ps1's Invoke-Tool.
It throws if read_clip fails, so a failed read can never pass for a text in a
comparison.
#>
function Read-Clip ([string] $Clip) {
    $read = Invoke-Tool 'read_clip' @{ clip_id = $Clip }
    if ($read.IsError -or $read.Blocks.Count -lt 2) { throw "read_clip $Clip failed: $($read.Text)" }
    return $read.Blocks[1]
}

<#
.SYNOPSIS
Check-CtrlCWhileLoading.ps1's verdict: PASS, INCONCLUSIVE or FAIL, and why,
from the Ctrl+C sender's exit code and errors, whether --play stopped within
30 s of it, --play's log, its exit code and whether its token file was left.
#>
function Get-CtrlCWhileLoadingResult ([int] $SenderExitCode, [string] $SenderErrors, [bool] $StoppedInTime, [string] $Log, [int] $ExitCode, [bool] $TokenFileLeft) {
    $stoppedLoading = $Log -match 'stopped before playing, while the kits were loading'
    $loaded = $Log -cmatch "(?m)^Loaded kits? "

    if ($SenderExitCode -ne 0) {
        return [pscustomobject] @{ Result = 'FAIL'; Detail = "the Ctrl+C sender failed (exit code $SenderExitCode; 4 means --play never said it was loading a kit, 5 that it ended first). Its errors: $SenderErrors" }
    }

    if (-not $StoppedInTime) {
        return [pscustomobject] @{ Result = 'FAIL'; Detail = "--play didn't stop within 30 s of the Ctrl+C" }
    }

    $clean = ($ExitCode -eq 0) -and -not $TokenFileLeft

    if ($stoppedLoading -and $clean) {
        return [pscustomobject] @{ Result = 'PASS'; Detail = 'stopped while the kit was loading; exit code 0; no token file left' }
    }

    if ($loaded -and $clean) {
        return [pscustomobject] @{ Result = 'INCONCLUSIVE'; Detail = 'the kit had loaded before the Ctrl+C landed, so this run proves nothing (it did stop cleanly); try -SampleRate 96000' }
    }

    # A kit that couldn't be loaded leaves nothing loading for the Ctrl+C to land in (PR #4's review, finding 10).
    $couldNot = [regex]::Match($Log, "(?m)^Couldn't load kit [^\r\n]*")

    if ($couldNot.Success) {
        return [pscustomobject] @{ Result = 'FAIL'; Detail = "--play couldn't load the kit, so there was no loading for the Ctrl+C to land in: $($couldNot.Value) Fix the kit, then run this again (exit code $ExitCode; token file left: $TokenFileLeft)" }
    }

    return [pscustomobject] @{ Result = 'FAIL'; Detail = "exit code $ExitCode; token file left: $TokenFileLeft" }
}
