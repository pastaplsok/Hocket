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

    Test-Stop 'how long it ran, at the end of the line' "${playing}stopped; this driver doesn't report xruns, and no audio callback took longer than its block; peak output level -8.2 dBFS; ran 20 min 31 s`n" 'ctrl-c' 0 $false @(
        'PASS --play stops cleanly on Ctrl+C: *',
        "NOTE Xruns: this driver doesn't report them*",
        'NOTE Late audio callbacks: no audio callback took longer than its block',
        'NOTE Peak output level: peak output level -8.2 dBFS',
        'NOTE Ran: 20 min 31 s')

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
        'FAIL The tests pass: no tests ran; see *')

    Test-Results 'CTest ran them all' (Get-TestRunResult 'The tests pass' (New-Log "${ctestHead}100% tests passed, 0 tests failed out of 22`n`nTotal Test time (real) = 301.20 sec`n") 0) @(
        'PASS The tests pass: 22 tests ran; 100% tests passed, 0 tests failed out of 22; see *')

    Test-Results 'CTest had a failure' (Get-TestRunResult 'The tests pass' (New-Log "${ctestHead}95% tests passed, 1 tests failed out of 22`n") 8) @(
        'FAIL The tests pass: 22 tests ran; 95% tests passed, 1 tests failed out of 22; see *')

    Test-Results 'doctest ran them all' (Get-TestRunResult 'The engine tests pass' (New-Log "[doctest] test cases:  170 |  170 passed | 0 failed | 0 skipped`n[doctest] Status: SUCCESS!`n") 0) @(
        'PASS The engine tests pass: 170 tests ran; *')

    Test-Results 'doctest ran none' (Get-TestRunResult 'The engine tests pass' (New-Log "[doctest] test cases:    0 |    0 passed | 0 failed | 0 skipped`n") 0) @(
        'FAIL The engine tests pass: no tests ran; see *')

    Test-Results 'a test program that crashed before its summary' (Get-TestRunResult 'The engine tests pass' (New-Log "[doctest] doctest version is `"2.4.11`"`n") -1073741819) @(
        'FAIL The engine tests pass: no tests ran; see *')

    #--------------------------------------------------------------------------
    # Finding 4: the kit check passed when the kit didn't load.
    Test-Results 'the kit loaded' (Get-KitLoadResult (New-Log "Loading kit 'electronic'`nLoaded kit 'electronic' in 41 ms`n") 'electronic') @(
        "PASS --play loads the bundled kit before playing: Loaded kit 'electronic' in 41 ms")

    Test-Results "the kit couldn't be loaded, as --play used to say it" (Get-KitLoadResult (New-Log "Loading kit 'electronic'`nLoaded in 41 ms`nNote: kit 'electronic': it couldn't be loaded: no samples.`n") 'electronic') @(
        "FAIL --play loads the bundled kit before playing: *")

    Test-Results "the kit couldn't be loaded" (Get-KitLoadResult (New-Log "Loading kit 'electronic'`nCouldn't load kit 'electronic': no samples, so its tracks are silent.`n") 'electronic') @(
        "FAIL --play loads the bundled kit before playing: *Couldn't load kit 'electronic'*")

    Test-Results 'a sample in the kit wouldn''t decode' (Get-KitLoadResult (New-Log "Loading kit 'electronic'`nLoaded kit 'electronic' in 41 ms`nNote: kit 'electronic': the sample for piece 'snare', 'snare.wav', isn't a WAV file.`n") 'electronic') @(
        "FAIL --play loads the bundled kit before playing: *Note: kit 'electronic'*")

    Test-Results 'another kit loaded, not this one' (Get-KitLoadResult (New-Log "Loading kit 'acoustic'`nLoaded kit 'acoustic' in 41 ms`n") 'electronic') @(
        "FAIL --play loads the bundled kit before playing: *")

    #--------------------------------------------------------------------------
    # Finding 8: clip texts compared ignoring case, and two failed reads alike.
    Test-Value 'the same text is the same' (Test-SameText "@length 1bar`n" "@length 1bar`n") $true
    Test-Value 'texts differing only in case differ' (Test-SameText "1.1 Eb2 1/4 v100`n" "1.1 EB2 1/4 v100`n") $false
    Test-Value 'two failed reads are not the same text' (Test-SameText $null $null) $false

    # And the recovery-copy checks passed when no copy was ever written.
    Test-Results 'a copy written, then removed' (Get-RecoveryCopyRemovedResult 'The copy goes' 'C:\copy\1' 0.4) @(
        'PASS The copy goes: within 0.4 s')
    Test-Results 'no copy written, so none to remove' (Get-RecoveryCopyRemovedResult 'The copy goes' $null 0) @(
        'FAIL The copy goes: no recovery copy was written, so there was none to remove')
    Test-Results 'a copy written earlier, none left' (Get-NoRecoveryCopyLeftResult 'None left' 'C:\copy\1' @()) @(
        'PASS None left: ')
    Test-Results 'no copy ever written, none left' (Get-NoRecoveryCopyLeftResult 'None left' $null @()) @(
        'FAIL None left: no recovery copy was written in this run, so none left proves nothing')

    #--------------------------------------------------------------------------
    # PR #4's review (2026-12-05): its throwaway tests' cases that the ones
    # above don't cover, each given output it should reject (or accept).
    Test-Results 'CTest ran 0 of 0' (Get-TestRunResult 'The tests pass' (New-Log "${ctestHead}100% tests passed, 0 tests failed out of 0`n") 0) @(
        'FAIL The tests pass: no tests ran; see *')
    Test-Results "a doctest summary in a test's output, but CTest ran none" (Get-TestRunResult 'The tests pass' (New-Log "[doctest] test cases: 12 | 12 passed | 0 failed`n100% tests passed, 0 tests failed out of 0`n") 0) @(
        'FAIL The tests pass: no tests ran; see *')
    Test-Results 'the kit loaded, but a piece peaks above full scale' (Get-KitLoadResult (New-Log "Loaded kit 'electronic' in 41 ms`nNote: kit 'electronic': piece kick's sample peaks at +0.40 dBFS, above full scale.`n") 'electronic') @(
        "FAIL --play loads the bundled kit before playing: *")
    Test-Results 'a kit with a longer name loaded' (Get-KitLoadResult (New-Log "Loaded kits 'electronic-2' and 'acoustic' in 9 ms`n") 'electronic') @(
        "FAIL --play loads the bundled kit before playing: *")
    Test-Results 'the line in lower case' (Get-KitLoadResult (New-Log "loaded kit 'electronic' in 9 ms`n") 'electronic') @(
        "FAIL --play loads the bundled kit before playing: *")
    Test-Results 'the kit loaded among others, another with a problem' (Get-KitLoadResult (New-Log "Loaded kits 'acoustic' and 'electronic' in 9 ms`nNote: kit 'acoustic': piece x's sample peaks at +1.00 dBFS, above full scale.`n") 'electronic') @(
        "PASS --play loads the bundled kit before playing: Loaded kits 'acoustic' and 'electronic' in 9 ms")
    Test-Value 'texts differing in their line endings differ' (Test-SameText "a`r`nb" "a`nb") $false
    Test-Value 'a failed read is no text' (Test-SameText 'x' $null) $false
    Test-Results 'a copy written, still there' (Get-RecoveryCopyRemovedResult 'The copy goes' 'C:\copy\1' $null) @(
        'FAIL The copy goes: still there after 3 s')
    Test-Results 'a copy written earlier, one left' (Get-NoRecoveryCopyLeftResult 'None left' 'C:\copy\1' @('C:\copy\2')) @(
        'FAIL None left: C:\copy\2')

    # Read-Clip, with read_clip's answers made up: a failed read never passes for a text.
    function Invoke-Tool ($Tool, $Arguments) { [pscustomobject] @{ IsError = $true; Text = "there's no clip clp-bass"; Blocks = @("there's no clip clp-bass") } }
    Test-Value 'read_clip failed' $(try { Read-Clip 'clp-bass' | Out-Null; 'read' } catch { 'threw' }) 'threw'
    function Invoke-Tool ($Tool, $Arguments) { [pscustomobject] @{ IsError = $false; Text = 'clip clp-bass'; Blocks = @('clip clp-bass') } }
    Test-Value 'read_clip answered without the text' $(try { Read-Clip 'clp-bass' | Out-Null; 'read' } catch { 'threw' }) 'threw'
    function Invoke-Tool ($Tool, $Arguments) { [pscustomobject] @{ IsError = $false; Text = 'clip clp-bass'; Blocks = @('clip clp-bass', "@length 2bars`n") } }
    Test-Value 'read_clip answered' (Read-Clip 'clp-bass') "@length 2bars`n"

    #--------------------------------------------------------------------------
    # Finding 10: Check-CtrlCWhileLoading.ps1, when the kit couldn't be
    # loaded, said FAIL with a reason that read like a pass.
    $verdict = Get-CtrlCWhileLoadingResult 0 '' $true "Loading kit 'electronic'`nstopped before playing, while the kits were loading`n" 0 $false
    Test-Value 'Ctrl+C landed while the kit loaded' $verdict.Result 'PASS'
    $verdict = Get-CtrlCWhileLoadingResult 0 '' $true "Loading kit 'electronic'`nLoaded kit 'electronic' in 41 ms`nPlaying on Windows Audio`n" 0 $false
    Test-Value 'the kit had loaded before the Ctrl+C' $verdict.Result 'INCONCLUSIVE'
    $verdict = Get-CtrlCWhileLoadingResult 0 '' $true "stopped before playing, while the kits were loading`n" 1 $true
    Test-Value 'it stopped while the kit loaded, but not cleanly' $verdict.Result 'FAIL'
    $verdict = Get-CtrlCWhileLoadingResult 0 '' $true "Loading kit 'electronic'`nCouldn't load kit 'electronic': no samples, so its tracks are silent.`nPlaying on Windows Audio`n" 0 $false
    Test-Value "the kit couldn't be loaded: FAIL" $verdict.Result 'FAIL'
    Test-Value "the kit couldn't be loaded, and the reason says so" ($verdict.Detail -clike "*Couldn't load kit 'electronic'*") $true

    #--------------------------------------------------------------------------
    # Step 11, part 3: playback carried on through the structural stress, from
    # the overview's transport line.
    $playing = "Tempo 120 BPM, 4/4. The song is 2 bars long, from 1.1 to 3.1.`nTransport: playing the whole song, 1.1 to 3.1, on a loop; the playhead is at 2.3.`n`nTracks, in display order:`n"
    Test-Results 'still playing' (Get-StillPlayingResult 'Plays on' $playing) @(
        'PASS Plays on: Transport: playing the whole song, 1.1 to 3.1, on a loop; the playhead is at 2.3.')
    Test-Results 'stopped' (Get-StillPlayingResult 'Plays on' "Tempo 120 BPM, 4/4.`nTransport: stopped. Play plays the whole song, 1.1 to 3.1, on a loop, from 1.1.`n") @(
        'FAIL Plays on: Transport: stopped. *')
    Test-Results 'playing, but no audio reaching the device' (Get-StillPlayingResult 'Plays on' "Transport: playing the whole song, 1.1 to 3.1, on a loop; the playhead is at 2.3. But audio isn't reaching the device: it has asked for none in 2.0 s (unplugged, or its driver stopped?), so nothing is heard.`n") @(
        "FAIL Plays on: Transport: playing *But audio isn't reaching the device*")
    Test-Results 'no transport line' (Get-StillPlayingResult 'Plays on' "there's no Hocket running") @(
        "FAIL Plays on: the overview has no transport line: there's no Hocket running")

    #--------------------------------------------------------------------------
    # Milestone 2, step 1: a run's own settings folder, and the person's left alone.
    $person = Join-Path $folder 'person\Settings.xml'
    New-SettingsFolder (Join-Path $folder 'settings-none') $person
    Test-Value 'with no settings of the person''s, the run starts with none' (Get-FileState (Join-Path $folder 'settings-none\Settings.xml')) 'none'

    New-Item -ItemType Directory -Path (Split-Path $person) | Out-Null
    [IO.File]::WriteAllText($person, "<PROPERTIES/>`r`n")
    $before = Get-FileState $person
    New-SettingsFolder (Join-Path $folder 'settings-copy') $person
    $copied = Join-Path $folder 'settings-copy\Settings.xml'
    Test-Value 'the run starts with a copy of the person''s settings' (Get-FileState $copied) $before
    [IO.File]::WriteAllText($copied, "<PROPERTIES>the run's</PROPERTIES>`r`n")
    Test-Value 'the run''s own settings aren''t the person''s' (Get-FileState $person) $before

    $check = "The person's Settings.xml is as it was, --play's own kept in the run's folder"
    Test-Results 'settings untouched' (Get-SettingsUntouchedResult $before (Get-FileState $person) $true) @("PASS ${check}: byte for byte")
    Test-Results 'no settings before or after' (Get-SettingsUntouchedResult 'none' 'none' $true) @("PASS ${check}: there was none, and there still is none")
    [IO.File]::WriteAllText($person, "<PROPERTIES />`r`n")
    Test-Results 'settings changed' (Get-SettingsUntouchedResult $before (Get-FileState $person) $true) @("FAIL ${check}: it changed during the run")
    Test-Results 'settings made during the run' (Get-SettingsUntouchedResult 'none' (Get-FileState $person) $true) @("FAIL ${check}: it changed during the run")
    Test-Results '--play used no folder of the run''s' (Get-SettingsUntouchedResult $before $before $false) @("FAIL ${check}: --play didn't use the run's own settings folder")

    #--------------------------------------------------------------------------
    # Compare-Play.ps1's comparison: what can't be the same twice doesn't count,
    # and anything else does.
    $id = '0123456789abcdef' * 2
    $record = [ordered] @{
        'together.txt' = "Opening Windows Audio: Out ...`r`nLoaded kit 'electronic' in 279 ms`r`nNote: a problem.`r`nanother Hocket is already running (process 123, API on port 46253)`r`n" +
                         "stopped; this driver doesn't report xruns, and no audio callback took longer than its block; the output was silent; ran 34 s`r`n"
        'stdout.txt'   = "Opening Windows Audio: Out ...`r`n"
        'stderr.txt'   = "Note: a problem.`r`n"
        'left.txt'     = "exit code 0`n== song\.hocket\id`n$id`n== song\.hocket\save.json`n{ `"time`": `"2026-12-22T18:41:05Z`" }`n== song\clips\bass.notes`n@length 2bars`n"
    }

    function Write-Record ([string] $Name, $Changes = @{}) {
        $run = Join-Path (Join-Path $folder $Name) 'together\a session'
        New-Item -ItemType Directory -Path $run | Out-Null
        foreach ($file in $record.Keys) { if ($Changes[$file] -ne 'gone') { [IO.File]::WriteAllText((Join-Path $run $file), $(if ($Changes[$file]) { $Changes[$file] } else { $record[$file] })) } }
        Join-Path $folder $Name
    }

    $before = Write-Record 'record-before'
    $run = 'together\a session'
    Test-Results 'the same record' (Compare-PlayRecords $before (Write-Record 'record-same')) @("PASS ${run}: ")

    $after = Write-Record 'record-times' @{
        'together.txt' = $record['together.txt'].Replace('279 ms', '305 ms').Replace('process 123', 'process 4567').Replace('ran 34 s', 'ran 1 min 2 s').Replace('no audio callback took longer than its block', '2 audio callbacks took longer than their block')
        'left.txt' = $record['left.txt'].Replace($id, 'f' * 32).Replace('2026-12-22T18:41:05Z', '2026-12-23T09:00:59Z')
    }
    Test-Results 'only what can''t be the same twice differs: shown, not counted' (Compare-PlayRecords $before $after) @(
        "PASS ${run}: ", "NOTE ${run}: before: *in 279 ms*ran 34 s; after: *in 305 ms*2 audio callbacks*ran 1 min 2 s")

    $n = 0
    foreach ($case in @(
        @('a line changed', 'together.txt', $record['together.txt'].Replace('silent', 'loud'), "*line 5: before*silent*after*loud*"),
        @('a line missing', 'together.txt', $record['together.txt'].Replace("Note: a problem.`r`n", ''), "*line 3: before 'Note: a problem.*"),
        @('two lines the other way round', 'together.txt', "Note: a problem.`r`nOpening Windows Audio: Out ...`r`n", '*line 1: *'),
        @('a line on the other stream', 'stdout.txt', "Opening Windows Audio: Out ...`r`nNote: a problem.`r`n", 'stdout.txt, line 2: *'),
        @('another exit code', 'left.txt', $record['left.txt'].Replace('exit code 0', 'exit code 1'), "left.txt, line 1: before 'exit code 0', after 'exit code 1'"),
        @('a file left with other text', 'left.txt', $record['left.txt'].Replace('2bars', '3bars'), "left.txt, line *: before '@length 2bars', after '@length 3bars'"),
        @('a line only spaced otherwise', 'stderr.txt', "Note:  a problem.`r`n", 'stderr.txt, line 1: *'),
        @('an output missing', 'stderr.txt', 'gone', 'stderr.txt is only in the record before'))) {
        $n++
        Test-Results "caught: $($case[0])" @(Compare-PlayRecords $before (Write-Record "record-$n" @{ $case[1] = $case[2] }) | Where-Object { $_.Result -ne 'NOTE' }) @("FAIL ${run}: $($case[3])")
    }

    New-Item -ItemType Directory -Path (Join-Path $folder 'record-empty') | Out-Null
    Test-Results 'no record to compare with' (Compare-PlayRecords (Join-Path $folder 'record-empty') $before) @('FAIL The records compared: *holds no record')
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
