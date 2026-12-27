param(
    [Parameter(Mandatory=$true)][string]$ServerAddress,
    [string]$IsoPath,
    [string]$OutputDirectory,
    [string]$Xorriso = 'xorriso.exe'
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$ip = $null
if ($ServerAddress -notmatch '^\d{1,3}(\.\d{1,3}){3}$' -or
    ![Net.IPAddress]::TryParse($ServerAddress, [ref]$ip) -or $ip.IPAddressToString -cne $ServerAddress) {
    throw 'Indiquez l IPv4 de la carte Windows selectionnee dans GaspardPXE.'
}
$compiler = (Get-Command $Xorriso -CommandType Application).Source
if (!$OutputDirectory) { $OutputDirectory = Join-Path $PSScriptRoot 'build-freebsd-i386' }
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
New-Item -ItemType Directory -Force -Path $output | Out-Null
$build = Join-Path $output ('.prepare-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $build | Out-Null
$media = 'FreeBSD-14.4-RELEASE-i386-disc1.iso'
$mirror = 'https://download.freebsd.org/releases/i386/i386/ISO-IMAGES/14.4'
$expectedHash = '7560fca3b0538d146b46a5802f981716168a1b052e0fa361b6e6cfedd6d0b50a'
$cachedIso = Join-Path $output $media

function Invoke-Iso {
    & $compiler @args
    if ($LASTEXITCODE -ne 0) { throw "xorriso a echoue (code $LASTEXITCODE)." }
}
function Write-UnixFile($Path, $Content) {
    [IO.File]::WriteAllText($Path, $Content.Replace("`r`n", "`n"), [Text.UTF8Encoding]::new($false))
}
try {
    if ($IsoPath) {
        $source = (Resolve-Path -LiteralPath $IsoPath).ProviderPath
    } elseif (Test-Path -LiteralPath $cachedIso -PathType Leaf) {
        $source = $cachedIso
    } else {
        $source = Join-Path $build $media
        Write-Host "Telechargement de $media (environ 1 Go)."
        & curl.exe --fail --location --retry 2 --output $source "$mirror/$media"
        if ($LASTEXITCODE -ne 0) { throw 'Le telechargement de l ISO a echoue.' }
    }
    if ((Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ne $expectedHash) {
        throw "La somme SHA-256 ne correspond pas au disc1 officiel FreeBSD 14.4 i386."
    }
    if ($source -eq (Join-Path $build $media)) {
        Move-Item -LiteralPath $source -Destination $cachedIso
        $source = $cachedIso
    }

    $source = $source.Replace('\', '/')
    Push-Location -LiteralPath $build
    try {
        $sets = 'public/freebsd-i386'
        New-Item -ItemType Directory -Path $sets -Force | Out-Null
        foreach ($file in 'base.txz', 'kernel.txz', 'MANIFEST') {
            Invoke-Iso -indev $source -osirrox on -extract "/usr/freebsd-dist/$file" "$sets/$file"
        }
        $manifest = @(Get-Content -LiteralPath "$sets/MANIFEST" | Where-Object { $_ -match '^(base|kernel)\.txz\t' })
        if ($manifest.Count -ne 2) { throw 'Manifest FreeBSD incomplet.' }
        Write-UnixFile "$build/$sets/MANIFEST" (($manifest -join "`n") + "`n")
        Invoke-Iso -indev $source -osirrox on -extract /etc/rc.local original-rc.local
        $rc = [IO.File]::ReadAllText((Join-Path $build 'original-rc.local'))
        Write-UnixFile "$build/installer-rc.local" ("export BSDINSTALL_DISTSITE='http://$($ServerAddress):8080/public/freebsd-i386'`n" + $rc)
        Write-UnixFile "$build/installer-fstab" "/dev/md0 / cd9660 ro 0 0`n"
        Write-UnixFile "$build/post-configure" @'
#!/bin/sh
set -eu
install -o root -g wheel -m 700 /gaspard/freebsd.sh "$1/root/freebsd.sh"
'@
        $postInstall = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'gaspardinstallscripts/freebsd.sh'))
        Write-UnixFile "$build/freebsd.sh" $postInstall
        Copy-Item -LiteralPath freebsd.sh -Destination public/freebsd.sh

        # Edit the ISO tree directly to retain FreeBSD permissions and symlinks.
        $rootNames = @(Invoke-Iso -indev $source -ls / '--') |
            ForEach-Object { $_.Trim().Trim("'") } |
            Where-Object { $_ -match '^[A-Za-z0-9_.-]+$' -and $_ -notin '.', '..' }
        if ('boot' -notin $rootNames -or 'usr' -notin $rootNames -or 'etc' -notin $rootNames) {
            throw 'Arborescence ISO FreeBSD introuvable.'
        }
        Invoke-Iso -indev $source -outdev installer-root.iso -boot_image any discard -overwrite on `
            -rm_r /boot /usr/freebsd-dist /usr/local /usr/include /usr/share/man /usr/share/doc /usr/share/examples '--' `
            -map installer-fstab /etc/fstab -map installer-rc.local /etc/rc.local `
            -map "$sets/MANIFEST" /usr/freebsd-dist/MANIFEST -map freebsd.sh /gaspard/freebsd.sh `
            -map post-configure /usr/libexec/bsdinstall/local.post-configure -commit

        Invoke-Iso -indev $source -osirrox on -extract /boot/loader.conf original-loader.conf
        $loader = [IO.File]::ReadAllText((Join-Path $build 'original-loader.conf')).TrimEnd() + "`n"
        $loader += @'
mfs_load="YES"
mfs_type="mfs_root"
mfs_name="/installer-root.iso"
vfs.root.mountfrom="cd9660:/dev/md0"
vfs.root.mountfrom.options="ro"
'@
        Write-UnixFile "$build/installer-loader.conf" ($loader + "`n")
        $remove = @($rootNames | Where-Object { $_ -ne 'boot' } | ForEach-Object { "/$_" })
        Invoke-Iso -indev $source -outdev FreeBSD-i386-PXE.iso -boot_image any discard -overwrite on `
            -rm_r @remove '--' -map installer-loader.conf /boot/loader.conf `
            -map installer-root.iso /installer-root.iso `
            -as mkisofs -b boot/cdboot -no-emul-boot -c boot/boot.catalog '--' -commit
        $ramMiB = [math]::Ceiling((Get-Item -LiteralPath installer-root.iso).Length / 1MB)
    } finally {
        Pop-Location
    }
    $public = Join-Path $output 'public'
    New-Item -ItemType Directory -Path (Join-Path $public 'freebsd-i386') -Force | Out-Null
    foreach ($file in 'base.txz', 'kernel.txz', 'MANIFEST') {
        Move-Item -LiteralPath (Join-Path $build "public/freebsd-i386/$file") -Destination (Join-Path $public "freebsd-i386/$file") -Force
    }
    Move-Item -LiteralPath (Join-Path $build 'public/freebsd.sh') -Destination (Join-Path $public 'freebsd.sh') -Force
    $preparedIso = Join-Path $output 'FreeBSD-i386-PXE.iso'
    Move-Item -LiteralPath (Join-Path $build 'FreeBSD-i386-PXE.iso') -Destination $preparedIso -Force
    Write-Host "Profil Image ISO / IMG : $preparedIso"
    Write-Host "Dossier HTTP public    : $public"
    Write-Host "Racine RAM             : $ramMiB Mio, hors noyau et installateur."
    Write-Host "Apres le premier demarrage sur disque, lancez sh /root/freebsd.sh en root."
} finally {
    $resolved = (Resolve-Path -LiteralPath $build).ProviderPath
    if ($resolved.StartsWith($output.TrimEnd('\', '/') + '\.prepare-', [StringComparison]::OrdinalIgnoreCase)) {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
