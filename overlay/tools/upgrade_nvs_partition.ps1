param(
    [string]$Port = '',
    [string]$Python = 'python',
    [switch]$Flash
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$firmware = Join-Path $root 'firmware'

if ([string]::IsNullOrWhiteSpace($Port)) {
    throw 'Specify the serial port with -Port COMx.'
}
$pythonCmd = Get-Command $Python -ErrorAction SilentlyContinue
if ($pythonCmd) { $Python = $pythonCmd.Source }
if (-not (Test-Path -LiteralPath $Python)) {
    throw "Python not found: $Python"
}

$old = Join-Path $firmware 'nvs_old_0x9000.bin'
$migrated = Join-Path $firmware 'nvs_migrated_0xC40000.bin'

Write-Host "Reading old NVS (0x9000, 0x30000) from $Port ..."
& $Python -m esptool --chip esp32s3 -p $Port -b 460800 read_flash 0x9000 0x30000 $old
if ($LASTEXITCODE -ne 0) {
    throw "old NVS read failed (exit $LASTEXITCODE)"
}

$oldBytes = [System.IO.File]::ReadAllBytes($old)
if ($oldBytes.Length -ne 0x30000) {
    throw "old NVS size is $($oldBytes.Length), expected 0x30000"
}

# New NVS partition is 1 MiB. Keep the old pages at the start and pad the
# rest with erased flash bytes so NVS sees the additional pages as empty.
$newBytes = New-Object byte[] 0x100000
[Array]::Fill($newBytes, [byte]0xFF)
[Array]::Copy($oldBytes, 0, $newBytes, 0, $oldBytes.Length)
[System.IO.File]::WriteAllBytes($migrated, $newBytes)
Write-Host "Generated migrated NVS image: $migrated ($($newBytes.Length) bytes)"

if (-not $Flash) {
    Write-Host 'No -Flash given; only generated the migrated image.'
    Write-Host "To write the new layout: .\tools\upgrade_nvs_partition.ps1 -Port $Port -Flash"
    exit 0
}

$partTable = Join-Path $root 'esp32\build\partition_table\partition-table.bin'
$app = Join-Path $root 'esp32\build\pokeemerald_francis.bin'
foreach ($p in @($partTable, $app, $migrated)) {
    if (-not (Test-Path -LiteralPath $p)) {
        throw "Missing file for flashing: $p (build the firmware first)"
    }
}

Write-Host 'Flashing new partition table, app, and migrated NVS (storage and bootloader unchanged) ...'
& $Python -m esptool --chip esp32s3 -p $Port -b 460800 `
    --before default_reset --after hard_reset `
    write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB `
    0x8000 $partTable `
    0x40000 $app `
    0xC40000 $migrated
if ($LASTEXITCODE -ne 0) {
    throw "flash failed (exit $LASTEXITCODE)"
}
Write-Host 'Done. The old NVS (with the initial save) was migrated to the 1 MiB NVS partition.'
