@echo off
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0upgrade_nvs_partition.ps1" %*
