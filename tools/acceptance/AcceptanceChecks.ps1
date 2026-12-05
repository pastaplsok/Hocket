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
