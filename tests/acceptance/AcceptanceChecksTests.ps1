# Tests for tools/acceptance/AcceptanceChecks.ps1: what Run-Acceptance.ps1 makes
# of the end of a --play run. Exits 1 if any case fails. CTest runs it.

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\..\tools\acceptance\AcceptanceChecks.ps1')

# A folder whose name is outside every Western ANSI code page, for the logs.
$folder = Join-Path ([IO.Path]::GetTempPath()) ("hocket-acceptance-tests $([char] 0x03B5)$([char] 0x03BB)$([char] 0x03BB) " + [IO.Path]::GetRandomFileName())
New-Item -ItemType Directory -Path $folder | Out-Null
$failures = 0

function Test-Stop ([string] $Name, [string] $Log, [string] $HowItEnded, [int] $ExitCode, [bool] $TokenFileLeft, [string[]] $Expected) {
    $logFile = Join-Path $folder 'play.log'
    [IO.File]::WriteAllText($logFile, $Log, (New-Object System.Text.UTF8Encoding($false)))

    $results = @(Get-StopResults -PlayLog $logFile -HowItEnded $HowItEnded -ExitCode $ExitCode -TokenFileLeft $TokenFileLeft)
    $actual = @($results | ForEach-Object { "$($_.Result) $($_.Check): $($_.Detail)" })
    $matched = $actual.Count -eq $Expected.Count

    for ($i = 0; $matched -and $i -lt $Expected.Count; $i++) {
        $matched = $actual[$i] -like $Expected[$i]
    }

    if ($matched) {
        Write-Host "ok: $Name"
    }
    else {
        $script:failures++
        Write-Host "FAILED: $Name"
        Write-Host "  expected:"
        $Expected | ForEach-Object { Write-Host "    $_" }
        Write-Host "  got:"
        $actual | ForEach-Object { Write-Host "    $_" }
    }
}

# A case's results against the patterns expected. -Failing marks a case whose fix
# hasn't landed (bug sweep area 4): it must not match yet, like doctest's should_fail.
function Test-Results ([string] $Name, $Results, [string[]] $Expected, [switch] $Failing) {
    $actual = @(@($Results) | ForEach-Object { "$($_.Result) $($_.Check): $($_.Detail)" })
    $matched = $actual.Count -eq $Expected.Count

    for ($i = 0; $matched -and $i -lt $Expected.Count; $i++) {
        $matched = $actual[$i] -like $Expected[$i]
    }

    Write-Outcome $Name $matched $Failing $Expected $actual
}

# A value against the one expected, compared exactly.
function Test-Value ([string] $Name, $Actual, $Expected, [switch] $Failing) {
    Write-Outcome $Name ($Actual -ceq $Expected) $Failing @("$Expected") @("$Actual")
}

function Write-Outcome ([string] $Name, [bool] $Matched, [bool] $Failing, [string[]] $Expected, [string[]] $Actual) {
    if ($Failing) {
        if ($Matched) {
            $script:failures++
            Write-Host "FAILED: $Name now gives what it should, so take its -Failing off"
        }
        else {
            Write-Host "ok (fails, as marked): $Name"
        }

        return
    }

    if ($Matched) {
        Write-Host "ok: $Name"
        return
    }

    $script:failures++
    Write-Host "FAILED: $Name"
    Write-Host "  expected:"
    $Expected | ForEach-Object { Write-Host "    $_" }
    Write-Host "  got:"
    $Actual | ForEach-Object { Write-Host "    $_" }
}

# Writes a log for a case, and returns its path.
function New-Log ([string] $Text) {
    $logFile = Join-Path $folder 'run.log'
    [IO.File]::WriteAllText($logFile, $Text, (New-Object System.Text.UTF8Encoding($false)))
    return $logFile
}

$playing = "Playing on Test: Speakers, 44100 Hz, 256 samples (5.8 ms)`nplaying 1.1 to 3.1 on a loop. Ctrl+C to stop.`n"

try {
    Test-Stop 'a clean stop over ASIO' "${playing}stopped; the driver reported 0 xruns, and no audio callback took longer than its block; the output was silent`n" 'ctrl-c' 0 $false @(
        'PASS --play stops cleanly on Ctrl+C: stopped; *token file removed*',
        'PASS No xruns: the driver reported 0 xruns',
        'NOTE Late audio callbacks: no audio callback took longer than its block',
        'NOTE Peak output level: the output was silent')

    Test-Stop 'xruns from the driver fail' "${playing}stopped; the driver reported 3 xruns, and no audio callback took longer than its block`n" 'ctrl-c' 0 $false @(
        'PASS --play stops cleanly on Ctrl+C: *',
        'FAIL No xruns: the driver reported 3 xruns',
        'NOTE Late audio callbacks: *')

    Test-Stop 'a driver that keeps no count, with late callbacks and a peak' "${playing}stopped; this driver doesn't report xruns, and 2 audio callbacks took longer than their block; peak output level -23.1 dBFS`n" 'ctrl-c' 0 $false @(
        'PASS --play stops cleanly on Ctrl+C: *',
        "NOTE Xruns: this driver doesn't report them*",
        'NOTE Late audio callbacks: 2 audio callbacks took longer than their block',
        'NOTE Peak output level: peak output level -23.1 dBFS')

    Test-Stop 'a crash on the way out, before "stopped" was written' $playing 'ctrl-c' -1073741819 $true @(
        "FAIL --play stops cleanly on Ctrl+C: it exited with code -1073741819 (0xC0000005)*no 'stopped' line*")

    Test-Stop 'a crash after "stopped" was written' "${playing}stopped; the driver reported 0 xruns, and no audio callback took longer than its block`n" 'ctrl-c' -1073741819 $false @(
        'FAIL --play stops cleanly on Ctrl+C: it exited with code -1073741819 (0xC0000005)*',
        'PASS No xruns: *',
        'NOTE Late audio callbacks: *')

    Test-Stop 'a clean exit code with no "stopped" line' $playing 'ctrl-c' 0 $false @(
        "FAIL --play stops cleanly on Ctrl+C: its log has no 'stopped' line*")

    Test-Stop 'it had stopped before Ctrl+C' "${playing}some error`n" 'already-exited' 1 $false @(
        'FAIL --play stops cleanly on Ctrl+C: it had already stopped before Ctrl+C was sent, with exit code 1*')

    Test-Stop 'it ignored Ctrl+C and was killed' $playing 'killed' -1 $true @(
        "FAIL --play stops cleanly on Ctrl+C: it didn't stop within 15 s of Ctrl+C, so it was killed")

    Test-Stop 'the token file was left behind' "${playing}stopped; the driver reported 0 xruns, and no audio callback took longer than its block`n" 'ctrl-c' 0 $true @(
        'FAIL --play stops cleanly on Ctrl+C: *token file removed: False*',
        'PASS No xruns: *',
        'NOTE Late audio callbacks: *')

    #--------------------------------------------------------------------------
    # Bug sweep area 4, finding 3: the tests' checks passed when no tests ran.
    $ctestHead = "Test project D:/Projects/Hocket/build/vs2026`n"

    Test-Results 'CTest found no tests' (Get-TestRunResult 'The tests pass' (New-Log "${ctestHead}No tests were found!!!`n") 0) @(
        'FAIL The tests pass: no tests ran; see *') -Failing

    Test-Results 'CTest ran them all' (Get-TestRunResult 'The tests pass' (New-Log "${ctestHead}100% tests passed, 0 tests failed out of 22`n`nTotal Test time (real) = 301.20 sec`n") 0) @(
        'PASS The tests pass: 22 tests ran; 100% tests passed, 0 tests failed out of 22; see *') -Failing

    Test-Results 'CTest had a failure' (Get-TestRunResult 'The tests pass' (New-Log "${ctestHead}95% tests passed, 1 tests failed out of 22`n") 8) @(
        'FAIL The tests pass: 22 tests ran; 95% tests passed, 1 tests failed out of 22; see *') -Failing

    Test-Results 'doctest ran them all' (Get-TestRunResult 'The engine tests pass' (New-Log "[doctest] test cases:  170 |  170 passed | 0 failed | 0 skipped`n[doctest] Status: SUCCESS!`n") 0) @(
        'PASS The engine tests pass: 170 tests ran; *') -Failing

    Test-Results 'doctest ran none' (Get-TestRunResult 'The engine tests pass' (New-Log "[doctest] test cases:    0 |    0 passed | 0 failed | 0 skipped`n") 0) @(
        'FAIL The engine tests pass: no tests ran; see *') -Failing

    Test-Results 'a test program that crashed before its summary' (Get-TestRunResult 'The engine tests pass' (New-Log "[doctest] doctest version is `"2.4.11`"`n") -1073741819) @(
        'FAIL The engine tests pass: no tests ran; see *') -Failing

    #--------------------------------------------------------------------------
    # Finding 4: the kit check passed when the kit didn't load.
    Test-Results 'the kit loaded' (Get-KitLoadResult (New-Log "Loading kit 'electronic'`nLoaded kit 'electronic' in 41 ms`n") 'electronic') @(
        "PASS --play loads the bundled kit before playing: Loaded kit 'electronic' in 41 ms") -Failing

    Test-Results "the kit couldn't be loaded, as --play used to say it" (Get-KitLoadResult (New-Log "Loading kit 'electronic'`nLoaded in 41 ms`nNote: kit 'electronic': it couldn't be loaded: no samples.`n") 'electronic') @(
        "FAIL --play loads the bundled kit before playing: *") -Failing

    Test-Results "the kit couldn't be loaded" (Get-KitLoadResult (New-Log "Loading kit 'electronic'`nCouldn't load kit 'electronic': no samples, so its tracks are silent.`n") 'electronic') @(
        "FAIL --play loads the bundled kit before playing: *Couldn't load kit 'electronic'*") -Failing

    Test-Results 'a sample in the kit wouldn''t decode' (Get-KitLoadResult (New-Log "Loading kit 'electronic'`nLoaded kit 'electronic' in 41 ms`nNote: kit 'electronic': the sample for piece 'snare', 'snare.wav', isn't a WAV file.`n") 'electronic') @(
        "FAIL --play loads the bundled kit before playing: *Note: kit 'electronic'*") -Failing

    Test-Results 'another kit loaded, not this one' (Get-KitLoadResult (New-Log "Loading kit 'acoustic'`nLoaded kit 'acoustic' in 41 ms`n") 'electronic') @(
        "FAIL --play loads the bundled kit before playing: *")

    #--------------------------------------------------------------------------
    # Finding 8: clip texts compared ignoring case, and two failed reads alike.
    Test-Value 'the same text is the same' (Test-SameText "@length 1bar`n" "@length 1bar`n") $true
    Test-Value 'texts differing only in case differ' (Test-SameText "1.1 Eb2 1/4 v100`n" "1.1 EB2 1/4 v100`n") $false -Failing
    Test-Value 'two failed reads are not the same text' (Test-SameText $null $null) $false -Failing

    # And the recovery-copy checks passed when no copy was ever written.
    Test-Results 'a copy written, then removed' (Get-RecoveryCopyRemovedResult 'The copy goes' 'C:\copy\1' 0.4) @(
        'PASS The copy goes: within 0.4 s')
    Test-Results 'no copy written, so none to remove' (Get-RecoveryCopyRemovedResult 'The copy goes' $null 0) @(
        'FAIL The copy goes: no recovery copy was written, so there was none to remove') -Failing
    Test-Results 'a copy written earlier, none left' (Get-NoRecoveryCopyLeftResult 'None left' 'C:\copy\1' @()) @(
        'PASS None left: ')
    Test-Results 'no copy ever written, none left' (Get-NoRecoveryCopyLeftResult 'None left' $null @()) @(
        'FAIL None left: no recovery copy was written in this run, so none left proves nothing') -Failing
}
finally {
    Remove-Item -Recurse -Force $folder -ErrorAction SilentlyContinue
}

if ($failures -gt 0) {
    Write-Host "$failures case(s) failed"
    exit 1
}

Write-Host 'All cases passed'
exit 0
