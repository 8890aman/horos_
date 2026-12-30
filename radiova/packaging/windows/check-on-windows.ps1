# Installs a Radiova setup on a clean Windows PC, runs its tests, opens a scan,
# takes pictures and uninstalls. Used by .github/workflows/windows-check.yml.
# With -Other it starts another viewer on the same PC with the same scan.
param(
    [Parameter(Mandatory)] [string] $Setup,
    [string] $Tests,
    [string] $Scan,
    [string] $Mesa,
    [string] $Other,
    [string] $Out = "out"
)
$ErrorActionPreference = "Stop"
$Out = (New-Item -ItemType Directory -Force $Out).FullName
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
$script:failed = 0
$rows = @()

function Report($what, $ok, $detail = "") {
    $mark = if ($ok) { "ok  " } else { "FAIL"; $script:failed++ }
    "$($mark | Select-Object -First 1)  $what  $detail" | Tee-Object -FilePath "$Out/result.txt" -Append
}

function Picture($name) {
    $area = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $image = New-Object System.Drawing.Bitmap $area.Width, $area.Height
    [System.Drawing.Graphics]::FromImage($image).CopyFromScreen($area.Location, [System.Drawing.Point]::Empty, $area.Size)
    $image.Save((Join-Path $Out "$name.png"))
}

# Seconds until the window is there and answers, and the memory it then holds.
function Start-App($exe, $name, $arguments, $settle) {
    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    $options = @{ FilePath = $exe; PassThru = $true }
    if ($arguments) { $options.ArgumentList = "`"$arguments`"" }
    $app = Start-Process @options
    while ($clock.Elapsed.TotalSeconds -lt 60 -and -not $app.HasExited) {
        $app.Refresh()
        if ($app.MainWindowHandle -ne 0 -and $app.Responding) { break }
        Start-Sleep -Milliseconds 50
    }
    $seconds = [math]::Round($clock.Elapsed.TotalSeconds, 2)
    Start-Sleep -Seconds $settle
    $app.Refresh()
    $alive = -not $app.HasExited
    $memory = if ($alive) { [math]::Round($app.PrivateMemorySize64 / 1MB) } else { 0 }
    Picture $name
    $code = if ($alive) { "" } else { "exit code $($app.ExitCode)" }
    Report "$name starts" $alive "window after $seconds s, $memory MB private memory after $settle s $code"
    return $app
}

function Stop-App($app) {
    $app = $app | Where-Object { $_ -is [System.Diagnostics.Process] } | Select-Object -First 1
    if ($app -and -not $app.HasExited) {
        $app.CloseMainWindow() | Out-Null
        if (-not $app.WaitForExit(10000)) { $app.Kill() }
    }
}

Get-CimInstance Win32_VideoController | ForEach-Object { "Graphics: $($_.Name)" } | Tee-Object "$Out/result.txt"

# --- Install -----------------------------------------------------------------
$install = Start-Process $Setup -ArgumentList "/S" -Wait -PassThru
$folder = Join-Path $env:ProgramFiles "Radiova"
$exe = Join-Path $folder "radiova.exe"
Report "installs" ($install.ExitCode -eq 0 -and (Test-Path $exe)) "exit code $($install.ExitCode)"

# --- Tests, with the installed DLLs --------------------------------------------
if ($Tests) {
    $work = Join-Path $env:RUNNER_TEMP "radiova-tests"
    Copy-Item $folder $work -Recurse
    Copy-Item "$Tests/*" $work -Recurse -Force
    $env:QT_QPA_PLATFORM = "offscreen"
    foreach ($test in Get-ChildItem $work -Filter "*Tests.exe") {
        $log = "$Out/$($test.BaseName).txt"
        $run = Start-Process $test.FullName -ArgumentList "-o", "`"$log,txt`"" -WorkingDirectory $work -PassThru
        $null = $run.Handle
        if (-not $run.WaitForExit(180000)) { $run.Kill(); Report $test.BaseName $false "timed out"; continue }
        $totals = (Select-String -Path $log -Pattern "^Totals" -ErrorAction SilentlyContinue).Line
        Report $test.BaseName ($run.ExitCode -eq 0) "$totals (exit code $($run.ExitCode))"
        Select-String -Path $log -Pattern "^FAIL" -Context 0, 3 -ErrorAction SilentlyContinue | ForEach-Object { $_.ToString() } | Tee-Object "$Out/result.txt" -Append
    }
    Remove-Item Env:QT_QPA_PLATFORM
}

# --- The real program ----------------------------------------------------------
Stop-App (Start-App $exe "radiova-first-start" $null 5)
Stop-App (Start-App $exe "radiova-second-start" $null 5)
if ($Mesa) {
    # This PC has no graphics card; Mesa draws 3D on the processor instead.
    Copy-Item "$Mesa/*.dll" $folder
}
if ($Scan) {
    $app = Start-App $exe "radiova-scan" $Scan 25
    [System.Windows.Forms.SendKeys]::SendWait("{ENTER}")
    Start-Sleep -Seconds 12
    Picture "radiova-viewer"
    Stop-App $app
}

# --- Another viewer, same PC, same scan ------------------------------------------
if ($Other) {
    Start-Process $Other -ArgumentList "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/CURRENTUSER" -Wait
    $found = Get-ChildItem "$env:LOCALAPPDATA/Programs", $env:ProgramFiles -Recurse -Filter "viewer*.exe" -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if ($found) {
        "Other viewer: $($found.FullName)" | Tee-Object "$Out/result.txt" -Append
        Stop-App (Start-App $found.FullName "other-first-start" $null 5)
        Stop-App (Start-App $found.FullName "other-second-start" $null 5)
        if ($Scan) { Stop-App (Start-App $found.FullName "other-scan" $Scan 25) }
    } else {
        "Other viewer: not found after its setup" | Tee-Object "$Out/result.txt" -Append
    }
}

# --- Uninstall ------------------------------------------------------------------
$remove = Get-ChildItem $folder -Filter "*ninst*.exe" | Select-Object -First 1
if ($Mesa) { Get-ChildItem $Mesa -Filter *.dll | ForEach-Object { Remove-Item (Join-Path $folder $_.Name) -ErrorAction SilentlyContinue } }
Start-Process $remove.FullName -ArgumentList "/S", "_?=$folder" -Wait
Report "uninstalls" (-not (Test-Path $exe))

Get-WinEvent -FilterHashtable @{ LogName = "Application"; ProviderName = "Application Error" } -ErrorAction SilentlyContinue |
    Where-Object { $_.Message -match "radiova|Tests.exe|viewer" } | ForEach-Object { $_.Message } | Tee-Object "$Out/crashes.txt"
exit $script:failed
