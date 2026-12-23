param(
    [Parameter(Mandatory = $true)]
    [string]$Save,

    [string]$Port = '',

    [string]$Python = 'python',

    [switch]$Flash,

    [switch]$NoBackup
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$tools = $PSScriptRoot
$firmware = Join-Path $root 'firmware'

if ([string]::IsNullOrWhiteSpace($Port)) {
    throw 'Specify the serial port with -Port COMx.'
}
$pythonCmd = Get-Command $Python -ErrorAction SilentlyContinue
if ($pythonCmd) { $Python = $pythonCmd.Source }
if (-not (Test-Path -LiteralPath $Python)) {
    throw "Python not found: $Python (use -Python to specify it)"
}
if (-not (Test-Path -LiteralPath $Save)) {
    throw "Save file not found: $Save"
}

$saveItem = Get-Item -LiteralPath $Save
if ($saveItem.Length -ne 131072) {
    throw "Only 131072-byte (128 KiB) Emerald .sav files are supported; got $($saveItem.Length) bytes."
}

New-Item -ItemType Directory -Force -Path $firmware | Out-Null

# Copy to a simple path so the CSV never needs quoting for spaces/commas.
$source = Join-Path $tools '_save_source.bin'
Copy-Item -Force -LiteralPath $Save -Destination $source

$csv = Join-Path $tools '_save_nvs.csv'
$nvs = Join-Path $firmware 'save_nvs.bin'
$lines = @(
    'key,type,encoding,value',
    'save,namespace,,',
    ('flash,file,binary,' + ($source -replace '\\', '/'))
)
[System.IO.File]::WriteAllLines($csv, $lines, [System.Text.UTF8Encoding]::new($false))

# Must match the nvs partition in esp32/partitions.csv.
$nvsOffset = '0xC40000'
$nvsSize = '0x100000'
& $Python -m esp_idf_nvs_partition_gen generate $csv $nvs $nvsSize
if ($LASTEXITCODE -ne 0) {
    throw "NVS image generation failed (exit $LASTEXITCODE)"
}
Remove-Item -Force -LiteralPath $csv, $source

$nvsItem = Get-Item -LiteralPath $nvs
Write-Host "Generated NVS image: $nvs ($($nvsItem.Length) bytes)"
Write-Host "Save file: $Save"
Write-Host 'Note: flashing NVS replaces the save only; current settings/clock return to defaults; the app firmware is untouched.'

if (-not $Flash) {
    Write-Host 'No -Flash given; only files were generated. To write:'
    Write-Host "  .\tools\flash_save.ps1 -Save `"$Save`" -Port $Port -Flash"
    exit 0
}

if (-not $NoBackup) {
    $stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
    $backup = Join-Path $firmware "save_nvs_backup_$stamp.bin"
    Write-Host "Backing up current NVS to: $backup"
    & $Python -m esptool --chip esp32s3 -p $Port -b 460800 read_flash $nvsOffset $nvsSize $backup
    if ($LASTEXITCODE -ne 0) {
        throw "NVS backup failed (exit $LASTEXITCODE); new save was not written."
    }
    Write-Host "NVS backup complete: $backup"
}

Write-Host "Writing NVS partition ($nvsOffset, size $nvsSize) to $Port ..."
& $Python -m esptool --chip esp32s3 -p $Port -b 460800 `
    --before default_reset --after hard_reset `
    write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB `
    $nvsOffset $nvs
if ($LASTEXITCODE -ne 0) {
    throw "NVS write failed (exit $LASTEXITCODE)"
}
Write-Host 'Done. Power-cycle the board; the game will load the new save and the app firmware is unchanged.'
