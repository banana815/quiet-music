[CmdletBinding()]
param(
    [ValidateNotNullOrEmpty()]
    [string[]] $ProcessName = @('QuietMusic', 'iTunes'),
    [Alias('Pid')]
    [ValidateRange(1, 2147483647)]
    [int[]] $ProcessId,
    [ValidateRange(10, 60)]
    [int] $DurationSeconds = 20,
    [ValidateRange(250, 5000)]
    [int] $SampleIntervalMilliseconds = 1000,
    [ValidateNotNullOrEmpty()]
    [string] $Label = 'unspecified',
    [string] $OutputPath
)

# Read-only sampling. The operator establishes playback and window state.
# -ProcessId alone selects those PIDs; with explicit -ProcessName it intersects
# both filters. No process is launched, paused, resumed, changed or terminated.
# Example groups (include all helpers, and select actual PIDs when available):
# iTunes,AppleMobileDeviceHelper / QuietMusicNative,amcore,native-helper
$ErrorActionPreference = 'Stop'
if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) { throw 'This sampler requires Windows.' }
foreach ($name in $ProcessName) {
    if ($name -notmatch '^[A-Za-z0-9_.-]+$' -or $name.EndsWith('.exe', [StringComparison]::OrdinalIgnoreCase)) {
        throw "Use exact process names without wildcards or the .exe suffix: $name"
    }
}
$filterNames = -not $ProcessId -or $PSBoundParameters.ContainsKey('ProcessName')
$ProcessName = @($ProcessName | Select-Object -Unique)
$ProcessId = @($ProcessId | Where-Object { $_ -gt 0 } | Select-Object -Unique)
if (-not ('QuietMusic.Measurement.NativeCpu' -as [type])) {
    Add-Type -Path (Join-Path $PSScriptRoot 'measurement/NativeCpu.cs')
}
$logicalProcessors = [Environment]::ProcessorCount
$samples = [Collections.Generic.List[object]]::new()
$tracked = @{}
$clock = [Diagnostics.Stopwatch]::StartNew()

function New-Reading($Id, $Name, $Cpu, $WorkingSet, $PrivateBytes, [bool] $Discovered) {
    $readable = $Cpu.Readable
    [pscustomobject]@{
        id = $Id
        name = $Name
        startedAtUtc = $(if ($readable) { [DateTime]::FromFileTimeUtc($Cpu.CreationTicks100ns).ToString('o') } else { $null })
        identityVerified = $readable
        exited = ($readable -and $Cpu.ExitTicks100ns -gt 0)
        discovered = $Discovered
        cpuReadable = $readable
        cpuError = $(if ($readable) { $null } else { "GetProcessTimes Win32 error $($Cpu.Error)" })
        cpuSampleCounter = $Cpu.Counter
        kernelTicks100ns = $(if ($readable) { $Cpu.KernelTicks100ns } else { $null })
        userTicks100ns = $(if ($readable) { $Cpu.UserTicks100ns } else { $null })
        cpuTicks100ns = $(if ($readable) { [long]$Cpu.KernelTicks100ns + [long]$Cpu.UserTicks100ns } else { $null })
        cpuSeconds = $(if ($readable) { ([double]$Cpu.KernelTicks100ns + [double]$Cpu.UserTicks100ns) / 10000000.0 } else { $null })
        workingSetBytes = $WorkingSet
        privateBytes = $PrivateBytes
    }
}
function Get-Snapshot {
    $result = @{}
    $processes = if ($ProcessId.Count) {
        @(Get-Process -Id $ProcessId -ErrorAction SilentlyContinue)
    } else {
        @(Get-Process -Name $ProcessName -ErrorAction SilentlyContinue)
    }
    foreach ($process in $processes) {
        try {
            $name = $process.ProcessName
            if ($filterNames -and $name -notin $ProcessName) { continue }
            $process.Refresh()
            $workingSet = $null; $privateBytes = $null
            try { $workingSet = $process.WorkingSet64; $privateBytes = $process.PrivateMemorySize64 } catch { }
            [int]$openError = 0
            $handle = [QuietMusic.Measurement.NativeCpu]::Open([uint32]$process.Id, [ref]$openError)
            $cpu = [QuietMusic.Measurement.NativeCpu]::Read($handle)
            if ($handle -eq [IntPtr]::Zero) { $cpu.Error = $openError }
            $key = if ($cpu.Readable) { '{0}:{1}' -f $process.Id, $cpu.CreationTicks100ns } else { '{0}:unknown' -f $process.Id }
            if ($cpu.Readable -and -not $tracked.ContainsKey($key)) {
                $tracked[$key] = [pscustomobject]@{handle=$handle;id=$process.Id;name=$name}
            } else {
                [QuietMusic.Measurement.NativeCpu]::Close($handle)
            }
            $result[$key] = New-Reading $process.Id $name $cpu $workingSet $privateBytes $true
        }
        catch [InvalidOperationException] { } # Discovery raced process exit; retained handles below still account for it.
        catch [ComponentModel.Win32Exception] { }
        finally { $process.Dispose() }
    }
    foreach ($key in @($tracked.Keys)) {
        if ($result.ContainsKey($key)) { continue }
        $entry = $tracked[$key]
        $cpu = [QuietMusic.Measurement.NativeCpu]::Read($entry.handle)
        $memory = if ($cpu.Readable -and $cpu.ExitTicks100ns -gt 0) { 0L } else { $null }
        $result[$key] = New-Reading $entry.id $entry.name $cpu $memory $memory $false
        if ($cpu.Readable -and $cpu.ExitTicks100ns -gt 0) {
            [QuietMusic.Measurement.NativeCpu]::Close($entry.handle)
            $tracked.Remove($key)
        }
    }
    return $result
}
function Get-Statistics([object[]] $Values) {
    $sorted = @($Values | Where-Object { $null -ne $_ } | Sort-Object)
    if ($sorted.Count -eq 0) { return $null }
    $middle = [int][Math]::Floor($sorted.Count / 2)
    $median = if ($sorted.Count % 2) { $sorted[$middle] } else { ($sorted[$middle - 1] + $sorted[$middle]) / 2 }
    [pscustomobject]@{
        median = [Math]::Round([double]$median, 3)
        p95 = [Math]::Round([double]$sorted[[int][Math]::Ceiling($sorted.Count * 0.95) - 1], 3)
        maximum = [Math]::Round([double]$sorted[-1], 3)
    }
}

try {
    $initial = Get-Snapshot
    if ($initial.Count -eq 0) { throw 'No matching process was observed. Start the intended player and verify its names/PIDs first.' }
    $previous = $initial
    $baselineTime = $clock.Elapsed.TotalSeconds
    $previousTime = $baselineTime
    $previousUtc = [DateTime]::UtcNow
    $startedUtc = $previousUtc
    while ($clock.Elapsed.TotalSeconds - $baselineTime -lt $DurationSeconds) {
        $remaining = [int][Math]::Ceiling(($DurationSeconds - ($clock.Elapsed.TotalSeconds - $baselineTime)) * 1000)
        Start-Sleep -Milliseconds ([Math]::Min($SampleIntervalMilliseconds, [Math]::Max(1, $remaining)))
        $current = Get-Snapshot
        $currentTime = $clock.Elapsed.TotalSeconds
        $currentUtc = [DateTime]::UtcNow
        $intervalSeconds = $currentTime - $previousTime
        $processSamples = @(
            foreach ($key in $current.Keys) {
                $item = $current[$key]
                $deltaTicks = $null
                $cpuInterval = $intervalSeconds
                $cpuError = $item.cpuError
                if ($item.cpuReadable) {
                    if ($previous.ContainsKey($key) -and $previous[$key].cpuReadable) {
                        $deltaTicks = [long]$item.cpuTicks100ns - [long]$previous[$key].cpuTicks100ns
                        $cpuInterval = ([double]$item.cpuSampleCounter - [double]$previous[$key].cpuSampleCounter) / [Diagnostics.Stopwatch]::Frequency
                        if ($deltaTicks -lt 0) { $deltaTicks = $null; $cpuError = 'CPU counter moved backwards; interval is invalid.' }
                    }
                    elseif ([DateTime]::Parse($item.startedAtUtc).ToUniversalTime() -ge $previousUtc) {
                        $deltaTicks = [long]$item.cpuTicks100ns # Born during this interval; include CPU since birth.
                    }
                    else { $cpuError = 'CPU baseline unavailable; interval is unknown, not zero.' }
                }
                # Keep integer 100ns ticks through subtraction. Do not clamp via
                # Math.Max(0, property-expression): PowerShell may bind Int32.
                $deltaSeconds = if ($null -ne $deltaTicks) { [double]$deltaTicks / 10000000.0 } else { $null }
                [pscustomobject]@{
                    id=$item.id; name=$item.name; startedAtUtc=$item.startedAtUtc
                    identityVerified=$item.identityVerified; exited=$item.exited; discovered=$item.discovered
                    cpuReadable=$item.cpuReadable; cpuError=$cpuError
                    cpuSampleCounter=$item.cpuSampleCounter; cpuIntervalSeconds=$cpuInterval
                    kernelTicks100ns=$item.kernelTicks100ns; userTicks100ns=$item.userTicks100ns
                    cpuTicks100ns=$item.cpuTicks100ns; cpuSeconds=$item.cpuSeconds
                    cpuDeltaTicks100ns=$deltaTicks; cpuDeltaSeconds=$deltaSeconds
                    workingSetMiB=$(if ($null -ne $item.workingSetBytes) { [Math]::Round($item.workingSetBytes / 1MB, 3) } else { $null })
                    privateMiB=$(if ($null -ne $item.privateBytes) { [Math]::Round($item.privateBytes / 1MB, 3) } else { $null })
                    cpuPercent=$(if ($null -ne $deltaSeconds -and $cpuInterval -gt 0) { [Math]::Round(100.0 * $deltaSeconds / $cpuInterval / $logicalProcessors, 3) } else { $null })
                }
            }
        )
        $cpuComplete = @($processSamples | Where-Object { $null -eq $_.cpuDeltaSeconds }).Count -eq 0
        $memoryComplete = @($processSamples | Where-Object { $null -eq $_.workingSetMiB -or $null -eq $_.privateMiB }).Count -eq 0
        $knownDelta = [double](($processSamples | Measure-Object -Property cpuDeltaSeconds -Sum).Sum)
        $samples.Add([pscustomobject]@{
            elapsedSeconds=$currentTime-$baselineTime; intervalSeconds=$intervalSeconds; sampledAtUtc=$currentUtc.ToString('o')
            processCount=@($processSamples | Where-Object { -not $_.exited }).Count
            cpuComplete=$cpuComplete; memoryComplete=$memoryComplete
            knownCpuDeltaSeconds=$knownDelta
            workingSetMiB=$(if ($memoryComplete) { [Math]::Round([double](($processSamples | Measure-Object -Property workingSetMiB -Sum).Sum),3) } else { $null })
            privateMiB=$(if ($memoryComplete) { [Math]::Round([double](($processSamples | Measure-Object -Property privateMiB -Sum).Sum),3) } else { $null })
            cpuPercent=$(if ($cpuComplete) { [Math]::Round([double](($processSamples | Measure-Object -Property cpuPercent -Sum).Sum),3) } else { $null })
            processes=$processSamples
        })
        $previous=$current; $previousTime=$currentTime; $previousUtc=$currentUtc
    }
    $duration = $previousTime - $baselineTime
    $processTotals = @(
        foreach ($group in ($samples.processes | Group-Object -Property id, startedAtUtc)) {
            $rows=@($group.Group); $first=$rows[0]; $last=$rows[-1]
            $baseline=@($initial.Values | Where-Object { $_.id -eq $first.id -and $_.startedAtUtc -eq $first.startedAtUtc } | Select-Object -First 1)
            $boundaryDelta=$null
            if ($baseline.Count -and $baseline[0].cpuReadable -and $last.cpuReadable) {
                $boundaryDelta=[long]$last.cpuTicks100ns-[long]$baseline[0].cpuTicks100ns
            }
            $complete=@($rows | Where-Object { $null -eq $_.cpuDeltaSeconds }).Count -eq 0
            $accounted=[long](($rows | Measure-Object -Property cpuDeltaTicks100ns -Sum).Sum)
            [pscustomobject]@{
                id=$first.id; name=$first.name; startedAtUtc=$first.startedAtUtc; observedSampleCount=$rows.Count
                exitObserved=(@($rows | Where-Object exited).Count -gt 0); cpuComplete=$complete
                firstCpuTicks100ns=$(if ($baseline.Count) { $baseline[0].cpuTicks100ns } else { $null })
                lastCpuTicks100ns=$last.cpuTicks100ns
                accountedCpuDeltaTicks100ns=$(if ($complete) { $accounted } else { $null })
                boundaryCpuDeltaTicks100ns=$boundaryDelta
                counterDifferenceTicks100ns=$(if ($complete -and $null -ne $boundaryDelta) { $accounted-$boundaryDelta } else { $null })
                workingSetMiB=Get-Statistics $rows.workingSetMiB; privateMiB=Get-Statistics $rows.privateMiB
                cpuPercent=Get-Statistics $rows.cpuPercent
            }
        }
    )
    $incomplete=@($samples | Where-Object { -not $_.cpuComplete }).Count
    $knownTotal=[double](($samples | Measure-Object -Property knownCpuDeltaSeconds -Sum).Sum)
    $report=[pscustomobject]@{
        schemaVersion=2; label=$Label; startedAtUtc=$startedUtc.ToString('o'); endedAtUtc=$previousUtc.ToString('o')
        durationSeconds=$duration; requestedDurationSeconds=$DurationSeconds
        requestedProcessNames=@(if ($filterNames) { $ProcessName }); requestedProcessIds=$ProcessId
        observedProcessNames=@($processTotals.name | Sort-Object -Unique)
        missingProcessNames=@(if ($filterNames) { $ProcessName | Where-Object { $_ -notin $processTotals.name } })
        missingProcessIds=@($ProcessId | Where-Object { $_ -notin $processTotals.id })
        logicalProcessorCount=$logicalProcessors; sampleCount=$samples.Count; incompleteCpuSampleCount=$incomplete
        cpuSource='GetProcessTimes with PROCESS_QUERY_LIMITED_INFORMATION; raw 100ns ticks'
        monotonicCounterFrequency=[Diagnostics.Stopwatch]::Frequency
        notes=@(
            'Playback/window state is supplied by the operator, not inferred by this script.'
            'Working-set sum can double-count shared pages. Private bytes are committed private memory, not resident RAM.'
            'CPU is normalized to all logical processors. Unreadable counters or missing baselines are null, never assumed zero.'
            'Held read-only handles retain final CPU counters for observed exits. Processes born and exited between discovery samples can be missed.'
            'Only the selected names/PIDs are included; helpers must be selected explicitly. Missing targets and observed exits require review before comparing full-duration runs.'
            'CounterDifferenceTicks100ns compares interval accounting with the raw first/last process counter boundary; expected zero.'
        )
        totals=[pscustomobject]@{
            processCount=Get-Statistics $samples.processCount; workingSetMiB=Get-Statistics $samples.workingSetMiB
            privateMiB=Get-Statistics $samples.privateMiB; cpuPercent=Get-Statistics $samples.cpuPercent
            knownCpuDeltaSeconds=$knownTotal
            cpuDeltaSeconds=$(if ($incomplete -eq 0) { $knownTotal } else { $null })
            weightedCpuPercent=$(if ($incomplete -eq 0) { 100.0*$knownTotal/$duration/$logicalProcessors } else { $null })
        }
        initialProcesses=@($initial.Values); perProcess=$processTotals; samples=$samples.ToArray()
    }
    $json=$report | ConvertTo-Json -Depth 9
    if ($OutputPath) {
        $absoluteOutput=[IO.Path]::GetFullPath($OutputPath)
        [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($absoluteOutput)) | Out-Null
        [IO.File]::WriteAllText($absoluteOutput,$json,[Text.UTF8Encoding]::new($false))
    }
    $json
}
finally {
    foreach ($entry in $tracked.Values) { [QuietMusic.Measurement.NativeCpu]::Close($entry.handle) }
    $clock.Stop()
}
