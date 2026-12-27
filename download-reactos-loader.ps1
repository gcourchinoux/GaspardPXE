$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$directory = Join-Path $PSScriptRoot 'ipxe'
New-Item -ItemType Directory -Path $directory -Force | Out-Null
$archivePath = Join-Path $directory 'syslinux-4.07.zip.download'
Add-Type -AssemblyName System.IO.Compression.FileSystem

try {
    Invoke-WebRequest -UseBasicParsing -Uri 'https://www.kernel.org/pub/linux/utils/boot/syslinux/4.xx/syslinux-4.07.zip' -OutFile $archivePath
    $archive = [IO.Compression.ZipFile]::OpenRead($archivePath)
    try {
        foreach ($file in @('pxelinux.0', 'chain.c32')) {
            $entry = $archive.Entries | Where-Object Name -CEQ $file | Select-Object -First 1
            if ($null -eq $entry -or $entry.Length -eq 0) { throw "Missing in Syslinux archive: $file" }
            $destination = Join-Path $directory ([IO.Path]::GetFileName($file))
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $destination, $true)
        }
    } finally { $archive.Dispose() }
} finally {
    if (Test-Path -LiteralPath $archivePath) { Remove-Item -LiteralPath $archivePath -Force }
}
