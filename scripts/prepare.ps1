#requires -Version 5.1
<#
.SYNOPSIS
Prepare a pinned pokeemerald-zh checkout for the ESP32-S3 port.

.DESCRIPTION
This script applies the overlay and source patch, creates the PC build
workspace, builds the 32-bit tools/data needed for the ESP32 build, and
generates the runtime resources and ESP32 data objects.

It intentionally does not flash hardware or build the PC executable.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Base,

    [string]$Msys2Root = $(if ($env:MSYS2_ROOT) { $env:MSYS2_ROOT } else { 'C:\msys64' }),

    [string]$Python = 'python',

    [ValidateRange(1, 64)]
    [int]$Jobs = 8,

    [string]$XtensaBin = '',

    [switch]$ForceApply,

    [switch]$AllowOtherBase
)

$ErrorActionPreference = 'Continue'
$ExpectedCommit = 'f1b0b1cb19d0293751a4765f6ab20f2ac7ee98af'
$RepoRoot = Split-Path -Parent $PSScriptRoot
$Overlay = Join-Path $RepoRoot 'overlay'
$Patch = Join-Path $RepoRoot 'patches\0001-upstream-source.patch'
$MarkerName = '.esp32-port-overlay'

function Fail {
    param([string]$Message)
    Write-Host "ERROR: $Message" -ForegroundColor Red
    exit 1
}

function Find-Executable {
    param([string]$Name, [string[]]$Additional = @())

    $cmd = Get-Command $Name -ErrorAction SilentlyContinue
    if ($cmd) {
        return $cmd.Source
    }
    foreach ($candidate in $Additional) {
        if ($candidate -and (Test-Path -LiteralPath $candidate)) {
            return (Resolve-Path -LiteralPath $candidate).Path
        }
    }
    return $null
}

if (-not (Test-Path -LiteralPath $Base)) {
    Fail "Base directory not found: $Base"
}
$Base = (Resolve-Path -LiteralPath $Base).Path

if (-not (Test-Path -LiteralPath $Overlay)) {
    Fail "overlay directory not found next to scripts/: $Overlay"
}
if (-not (Test-Path -LiteralPath $Patch)) {
    Fail "patch not found: $Patch"
}

foreach ($name in @('src', 'include', 'graphics', 'tools', 'Makefile', 'Makefile_pc', 'charmap.txt')) {
    if (-not (Test-Path -LiteralPath (Join-Path $Base $name))) {
        Fail "Base does not look like a full pokeemerald-zh checkout (missing $name): $Base"
    }
}

if ($Base -match '\s') {
    Write-Host "WARNING: the base path contains spaces. The upstream 32-bit makefiles may fail; prefer a path without spaces." -ForegroundColor Yellow
}

$git = Find-Executable 'git' @(
    (Join-Path $Msys2Root 'usr\bin\git.exe'),
    (Join-Path $Msys2Root 'mingw64\bin\git.exe'),
    (Join-Path $Msys2Root 'mingw32\bin\git.exe')
)
if (-not $git) {
    Fail "git was not found. Install Git for Windows (or MSYS2 git) and put it on PATH."
}

if ((Test-Path -LiteralPath (Join-Path $Base '.git')) -and (-not $AllowOtherBase)) {
    $head = (& $git -C $Base rev-parse HEAD 2>$null | Select-Object -First 1)
    if ($LASTEXITCODE -eq 0 -and $head -and ($head.Trim() -ne $ExpectedCommit)) {
        Fail @"
Base HEAD is $($head.Trim()), but this overlay targets $ExpectedCommit.
Check out the pinned upstream commit, or pass -AllowOtherBase if you know
the patch still applies.
"@
    }
}

$marker = Join-Path $Base $MarkerName
$pc = Join-Path $Base 'pc_build'

function Ensure-PcBuild {
    if (-not (Test-Path -LiteralPath $pc)) {
        Write-Host 'Creating pc_build from the upstream tree...'
        New-Item -ItemType Directory -Path $pc -ErrorAction Stop | Out-Null

        # Build files and root resources. Hidden Git metadata is not needed.
        Get-ChildItem -LiteralPath $Base -File | Where-Object { -not $_.Name.StartsWith('.') } |
            ForEach-Object {
                Copy-Item -LiteralPath $_.FullName -Destination $pc -Force -ErrorAction Stop
            }

        foreach ($dir in @('asm', 'constants', 'data', 'graphics', 'sound', 'resources', 'tools')) {
            $source = Join-Path $Base $dir
            if (-not (Test-Path -LiteralPath $source)) {
                Fail "Upstream base is missing required directory: $source"
            }
            Copy-Item -LiteralPath $source -Destination $pc -Recurse -Force -ErrorAction Stop
        }
    }

    # The PC makefiles expect include/ and src/ to resolve to the shared tree.
    $srcLink = Join-Path $pc 'src'
    $includeLink = Join-Path $pc 'include'
    if (-not (Test-Path -LiteralPath $srcLink)) {
        New-Item -ItemType Junction -Path $srcLink -Target (Join-Path $Base 'src') -ErrorAction Stop | Out-Null
    }
    if (-not (Test-Path -LiteralPath $includeLink)) {
        New-Item -ItemType Junction -Path $includeLink -Target (Join-Path $Base 'include') -ErrorAction Stop | Out-Null
    }
}

if ((Test-Path -LiteralPath $marker) -and (-not $ForceApply)) {
    Write-Host "Overlay already marked as applied; keeping existing source files (including port_hw.c)."
}
else {
    if ($ForceApply -and (Test-Path -LiteralPath $marker)) {
        Write-Host 'WARNING: -ForceApply will overwrite files supplied by overlay/ (including port_hw.c).' -ForegroundColor Yellow
    }

    Ensure-PcBuild

    Write-Host 'Copying overlay files...'
    Copy-Item -Path (Join-Path $Overlay '*') -Destination $Base -Recurse -Force -ErrorAction Stop

    Write-Host 'Applying upstream source patch...'
    $checkOut = & $git -C $Base apply --check --ignore-whitespace $Patch 2>&1
    if ($LASTEXITCODE -eq 0) {
        $applyOut = & $git -C $Base apply --ignore-whitespace $Patch 2>&1
        if ($LASTEXITCODE -ne 0) {
            $applyOut | Select-Object -Last 20 | ForEach-Object { Write-Host $_ }
            Fail "git apply failed for $Patch"
        }
    }
    else {
        $reverseOut = & $git -C $Base apply --reverse --check --ignore-whitespace $Patch 2>&1
        if ($LASTEXITCODE -eq 0) {
            Write-Host 'Patch is already applied; skipping it.'
        }
        else {
            $checkOut | Select-Object -Last 20 | ForEach-Object { Write-Host $_ }
            Fail "The source patch does not apply. Use the pinned upstream commit $ExpectedCommit and a clean checkout."
        }
    }

    Set-Content -LiteralPath $marker -Encoding Ascii -Value "applied $ExpectedCommit $(Get-Date -Format o)"
}

Ensure-PcBuild

$makeExe = Join-Path $Msys2Root 'usr\bin\make.exe'
$gccExe = Join-Path $Msys2Root 'mingw32\bin\i686-w64-mingw32-gcc.exe'
$cppExe = Join-Path $Msys2Root 'mingw32\bin\i686-w64-mingw32-cpp.exe'
if (-not (Test-Path -LiteralPath $makeExe)) {
    Fail "MSYS2 make not found at $makeExe. Pass -Msys2Root or install MSYS2 make."
}
if (-not (Test-Path -LiteralPath $gccExe)) {
    Fail "32-bit MinGW gcc not found at $gccExe. Install the MSYS2 mingw-w64-i686 toolchain."
}
if (-not (Test-Path -LiteralPath $cppExe)) {
    Fail "32-bit MinGW cpp not found at $cppExe."
}

$sourceMakefile = Join-Path $pc 'Makefile_pc'
if (-not (Test-Path -LiteralPath $sourceMakefile)) {
    Fail "pc_build/Makefile_pc is missing. The overlay was not applied correctly."
}
$makeText = Get-Content -LiteralPath $sourceMakefile -Raw
if ($makeText -notmatch 'prepare-assets') {
    Fail "pc_build/Makefile_pc does not provide the prepare-assets target. Check the overlay/patch versions."
}

# Record the MSYS2 runtime directory so the ESP-IDF preproc launcher can find
# the 32-bit DLLs without a hard-coded C:\msys64 path.
Set-Content -LiteralPath (Join-Path $pc '.msys2_root') -Encoding Ascii -Value $Msys2Root

$oldPath = $env:Path
$env:Path = "$(Join-Path $Msys2Root 'mingw32\bin');$(Join-Path $Msys2Root 'usr\bin');$env:Path"

Write-Host 'Running PC asset preparation (tools + converted assets + PC data objects)...'
& $makeExe -C $pc -f Makefile_pc "-j$Jobs" TARGET_PLATFORM=PLATFORM_WIN32 `
    LD_SCRIPT=ld_script_modern.ld C_SUBDIR=../src prepare-assets
if ($LASTEXITCODE -ne 0) {
    Write-Host 'PC asset preparation failed.' -ForegroundColor Red
    Write-Host 'If the tools failed to build because png.h or pkg-config is missing, install the' -ForegroundColor Yellow
    Write-Host 'MSYS2 32-bit libpng development package and pkg-config (see docs/BUILD.md).' -ForegroundColor Yellow
    Fail 'make prepare-assets failed.'
}

$env:Path = $oldPath

if (Test-Path -LiteralPath $Python) {
    $pythonExe = (Resolve-Path -LiteralPath $Python).Path
} else {
    $pythonExe = Find-Executable $Python
}
if (-not $pythonExe) {
    Fail "Python was not found. Use -Python <path> or install Python 3."
}

$runtimeTool = Join-Path $Base 'tools\make_runtime_resources.py'
$soundTool = Join-Path $Base 'tools\build_sound_pack.py'
$dataTool = Join-Path $Base 'tools\gen_esp32_data.py'
foreach ($tool in @($runtimeTool, $soundTool, $dataTool)) {
    if (-not (Test-Path -LiteralPath $tool)) {
        Fail "Required generator is missing: $tool"
    }
}

$env:PYTHONIOENCODING = 'utf-8'

Write-Host 'Generating runtime strings, font and asset pack...'
& $pythonExe $runtimeTool --upstream $Base --project $Base
if ($LASTEXITCODE -ne 0) {
    Fail 'make_runtime_resources.py failed.'
}

Write-Host 'Generating sound pack and portable songs_blob.S...'
& $pythonExe $soundTool --project-root $Base
if ($LASTEXITCODE -ne 0) {
    Fail 'build_sound_pack.py failed.'
}

$rodataObjects = 'battle_ai_scripts,battle_anim_scripts,battle_scripts_1,battle_scripts_2,contest_ai_scripts,field_effect_scripts,mystery_event_script_cmd_table'
$dataArgs = @(
    '--root', $pc,
    '--out-dir', (Join-Path $Base 'esp32\data'),
    '--cpp', $cppExe,
    '--msys-prefix', $Msys2Root,
    '--rodata-objects', $rodataObjects,
    '--include-berry-fix-data',
    '--aif2pcm', (Join-Path $pc 'tools\aif2pcm\aif2pcm.exe'),
    '--jobs', ([Math]::Min($Jobs, 4)).ToString()
)
if ($XtensaBin) {
    $dataArgs += @('--xtensa-bin', $XtensaBin)
}

Write-Host 'Generating ESP32 data objects...'
& $pythonExe $dataTool @dataArgs
if ($LASTEXITCODE -ne 0) {
    Fail 'gen_esp32_data.py failed. If it could not find the Xtensa assembler, pass -XtensaBin or set IDF_TOOLS_PATH.'
}

foreach ($required in @(
    (Join-Path $Base 'esp32\assets\a.pak'),
    (Join-Path $Base 'native\sound\songs.bin'),
    (Join-Path $Base 'native\sound\songs_blob.S'),
    (Join-Path $Base 'src\port_sound_pack.c'),
    (Join-Path $Base 'esp32\data\event_scripts.o')
)) {
    if (-not (Test-Path -LiteralPath $required)) {
        Fail "Preparation did not produce expected file: $required"
    }
}

Write-Host ''
Write-Host 'Preparation complete.' -ForegroundColor Green
Write-Host "Next: implement your board in $Base\platform\esp32\port_hw.c"
Write-Host 'and adjust board_config.h / sdkconfig.defaults for your hardware.'
Write-Host ''
Write-Host 'Then build the ESP32 firmware with an ESP-IDF 5.5.x environment:'
Write-Host "  cd `"$Base\esp32`""
Write-Host '  idf.py set-target esp32s3'
Write-Host '  idf.py build'
Write-Host ''
Write-Host 'The prepared firmware is at esp32\build\pokeemerald_francis.bin.'
