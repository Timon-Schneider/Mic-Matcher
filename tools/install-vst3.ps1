<#
.SYNOPSIS
    Installs the built Mic Matcher VST3 so your DAW can load it.

.DESCRIPTION
    Copies build\MicMatcher_artefacts\<Config>\VST3\Mic Matcher.vst3 into the system VST3 folder
    (C:\Program Files\Common Files\VST3), replacing an older version.

    With -Link it instead puts a directory junction there that points at the build output. Every
    later build is then picked up automatically and this script never has to run again.

    Writing to Program Files needs administrator rights, so the script asks for them (UAC prompt).
    Windows does not let a plugin be replaced while a DAW has it loaded: close the DAW first.

.EXAMPLE
    .\tools\install-vst3.ps1
    Copies the current build.

.EXAMPLE
    .\tools\install-vst3.ps1 -Link
    One-time setup: the DAW always uses the latest build.
#>
param(
    [switch] $Link,
    [string] $Config = "Release",
    # VST3 folder to install into (default: the system one)
    [string] $Destination = "",
    # used internally when the script re-launches itself with administrator rights
    [string] $LogFile = ""
)

$ErrorActionPreference = "Stop"
$name   = "Mic Matcher.vst3"
$repo   = Split-Path -Parent $PSScriptRoot
$source = Join-Path $repo "build\MicMatcher_artefacts\$Config\VST3\$name"
$dll    = Join-Path $source "Contents\x86_64-win\$name"
if ($Destination -eq "") {
    $common = if ($env:CommonProgramW6432) { $env:CommonProgramW6432 } else { $env:CommonProgramFiles }
    $Destination = Join-Path $common "VST3"
}
$dest = Join-Path $Destination $name

function Say([string] $text, [string] $colour = "Gray") {
    Write-Host $text -ForegroundColor $colour
    if ($LogFile) { Add-Content -LiteralPath $LogFile -Value $text }
}

function Test-Writable([string] $dir) {
    try {
        if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir | Out-Null }
        $probe = Join-Path $dir (".write-test-" + [guid]::NewGuid())
        [IO.File]::WriteAllText($probe, "")
        Remove-Item -LiteralPath $probe
        return $true
    } catch {
        return $false
    }
}

function Test-Link([string] $path) {
    $item = Get-Item -LiteralPath $path -Force -ErrorAction SilentlyContinue
    return [bool] ($item -and ($item.Attributes -band [IO.FileAttributes]::ReparsePoint))
}

if (-not (Test-Path -LiteralPath $dll)) {
    Say "No build found at`n  $source`nBuild first:  cmake --build build --config $Config" Red
    exit 1
}

# Program Files needs administrator rights: run this script again elevated and show what it printed.
# (The log lives in the build folder, which both the normal and the elevated process can reach.)
if (-not $LogFile -and -not (Test-Writable $Destination)) {
    $log = Join-Path $repo ("build\install-vst3-" + [guid]::NewGuid() + ".log")
    $argList = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "`"$PSCommandPath`"",
                 "-Config", $Config, "-Destination", "`"$Destination`"", "-LogFile", "`"$log`"")
    if ($Link) { $argList += "-Link" }
    Write-Host "Administrator rights are needed to write to $Destination - please confirm the Windows prompt."
    try {
        $p = Start-Process -FilePath (Get-Process -Id $PID).Path -Verb RunAs -ArgumentList $argList -Wait -PassThru
    } catch {
        Write-Host "Cancelled - nothing was installed." -ForegroundColor Yellow
        exit 1
    }
    if (Test-Path -LiteralPath $log) {
        Get-Content -LiteralPath $log | ForEach-Object { Write-Host $_ }
        Remove-Item -LiteralPath $log
    }
    exit $p.ExitCode
}

try {
    if (Test-Path -LiteralPath $dest) {
        if (Test-Link $dest) {
            # removes only the link itself, never the build it points to
            [IO.Directory]::Delete($dest, $false)
        } else {
            $oldDll = Join-Path $dest "Contents\x86_64-win\$name"
            if (Test-Path -LiteralPath $oldDll) {
                try {
                    [IO.File]::Open($oldDll, "Open", "ReadWrite", "None").Dispose()
                } catch {
                    Say "Mic Matcher is in use (probably loaded in your DAW). Close the DAW, then run this again. Nothing was changed." Yellow
                    exit 2
                }
            }
            Remove-Item -LiteralPath $dest -Recurse -Force
        }
    }

    if ($Link) {
        New-Item -ItemType Junction -Path $dest -Target $source | Out-Null
        Say "Linked  $dest" Green
        Say "    ->  $source"
        Say "Every new build is now used automatically - restart the DAW (or reload the plugin) to pick it up."
    } else {
        Copy-Item -LiteralPath $source -Destination $Destination -Recurse
        Say "Installed  $dest" Green
        Say ("Build from " + (Get-Item -LiteralPath $dll).LastWriteTime.ToString("yyyy-MM-dd HH:mm:ss"))
    }
    exit 0
} catch {
    Say ("Install failed: " + $_.Exception.Message) Red
    exit 1
}
