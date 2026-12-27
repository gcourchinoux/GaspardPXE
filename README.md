# GaspardPXE

**A native Windows PXE boot and OS deployment server powered by iPXE.**

GaspardPXE lets you boot compatible ISO and IMG images over a local network instead of preparing a separate bootable USB drive for every test or installation. It runs on Windows 10 and 11 and serves boot images directly from disk.

[Download the latest release](https://github.com/gcourchinoux/GaspardPXE/releases/latest) · [Source code](https://github.com/gcourchinoux/GaspardPXE) · [BSD 2-Clause License](LICENSE)

<p align="center">
  <img src="pictures/GaspardPXE.png" alt="GaspardPXE Windows interface" width="850">
</p>

## Why GaspardPXE?

- **Skip USB preparation:** boot supported operating-system installers and live images over Ethernet.
- **Test operating systems quickly:** try compatible boot images on a PXE-capable PC without first installing them.
- **Simple two-PC setup:** use one Windows server with a dedicated Ethernet adapter and one client PC that supports PXE network boot.
- **iPXE-based booting:** GaspardPXE uses iPXE loaders for BIOS and UEFI clients.
- **Useful for IT teams and sysadmins:** serve installation media, test configurations, and deploy free and open-source operating systems on a lab network.
- **Suitable for isolated cybersecurity labs:** repeat OS boot tests on a dedicated network without disturbing a production LAN.

GaspardPXE was created by **Gaspard COURCHINOUX**, creator of [GaspardOS](https://courchinoux.org).

## Real hardware test

The photos below show a Panasonic Let's Note CF-SZ6 running GaspardPXE and an IBM ThinkPad X60 booting as the PXE client.

<p align="center">
  <img src="pictures/test_IBM_panasonic/5875495714991838312.jpg" alt="Panasonic CF-SZ6 PXE server connected to a ThinkPad X60 client" width="700">
</p>

<p align="center">
  <img src="pictures/test_IBM_panasonic/5875495714991838313.jpg" alt="GaspardPXE server log showing DHCP and TFTP activity during the ThinkPad X60 boot test" width="700">
</p>

## Features and boot profiles

- **ISO / IMG:** iPXE `sanboot` over HTTP. The supplied loaders cover x86 BIOS and x64 UEFI with Secure Boot disabled. Actual boot compatibility depends on the image.
- **Windows x64 installation:** boot WinPE with `wimboot`, then download the installation image to an NTFS volume on the client.
- **FreeBSD (BIOS, NFS):** chain-load `pxeboot` and use an NFS root.
- **NetBSD (BIOS, TFTP):** chain-load `pxeboot_ia32.bin` and transfer the installation kernel over TFTP.
- **ReactOS (BIOS, LiveCD in RAM):** load a ReactOS LiveCD through PXELINUX and FreeLoader.
- **Public HTTP folder:** optionally serve files from a selected directory without authentication.

The interface starts in English. Select **French** in the **Language** list to switch languages.

## Download

Download the latest published Windows build from [GitHub Releases](https://github.com/gcourchinoux/GaspardPXE/releases/latest). Keep the `ipxe` folder beside `GaspardPXE.exe`; it contains the boot loaders and other runtime files.

If a release does not include the required loaders, build them from source as described below.

## Build from source

Requirements:

- Windows 10 or 11
- Visual Studio 2026 with the **Desktop development with C++** workload and Windows SDK
- `nmake`, available in the **x64 Native Tools Command Prompt for VS 2026**

From the repository directory, run:

```bat
nmake
nmake ipxe
GaspardPXE.exe
```

`nmake ipxe` downloads the iPXE loaders from the [official iPXE site](https://boot.ipxe.org/). Optional targets:

```bat
nmake dist
nmake reactos
nmake help
```

`nmake dist` builds the application, downloads the iPXE and ReactOS boot assets, and creates `GaspardPXE.zip` in the repository root. The archive contains the executable, its runtime dependencies in the `ipxe` folder, and the license. It also includes `GaspardPXE.chm` if that optional guide has been built. Internet access is required to download the boot assets.

`nmake reactos` downloads the PXELINUX files used by the ReactOS profile. `nmake help` builds the Windows CHM guide when HTML Help Workshop is installed. To use a different compiler path, run `nmake help HHC="C:\path\to\hhc.exe"`.

## Quick start

1. Connect the server's dedicated Ethernet adapter directly to the client, or connect both PCs to an isolated switch or VLAN.
2. Assign the server adapter a static IPv4 address, for example `192.168.50.1/24`, with no gateway. Do not use a network that already has another DHCP server or conflicting static addresses.
3. Start GaspardPXE. Select the network adapter, choose a PXE profile, browse to the image or files it needs, and click **Start**.
4. On the client, select IPv4 network boot in BIOS or UEFI. The server log shows DHCP, TFTP, and HTTP activity. Click **Stop** when finished to release the ports.

GaspardPXE binds DHCP to the selected adapter's IPv4 address on UDP port 67. TFTP uses UDP port 69 and a dynamic UDP transfer port. HTTP uses TCP port 8080. Allow the application through Windows Firewall on the dedicated network if required.

> **Network safety:** DHCP can interfere with other devices. Use a dedicated, isolated network and do not connect the PXE server to a shared or production network unless you have configured it appropriately.

### Troubleshooting DHCP port 67

If the log reports `DHCP UDP 67 unavailable (10048)`, another local service may already be using that port on the selected adapter. Identify the process with PowerShell:

```powershell
$ownerPid = (Get-NetUDPEndpoint -LocalPort 67).OwningProcess
Get-CimInstance Win32_Service |
    Where-Object ProcessId -eq $ownerPid |
    Select-Object Name, DisplayName
```

## Windows x64 installation from an ISO

1. Select **Windows x64 installation (ISO)** and choose a Windows ISO. GaspardPXE reads `sources\boot.wim` and `sources\install.wim` or `sources\install.esd` from a single-partition UDF ISO.
2. Click **Start** and boot the x64 client over IPv4. Use UEFI for Windows 11. GaspardPXE also provides DHCP leases to WinPE; [iPXE wimboot](https://ipxe.org/wimboot) loads WinPE over HTTP.
3. In WinPE, enter the drive letter of an NTFS volume that will remain available during setup. The client downloads the installation image to this volume, so make sure it has enough free space.
4. Windows Setup starts using the downloaded image. Keep the volume containing `GaspardPXE-*.wim` or `GaspardPXE-*.esd` until installation is complete.

The `ipxe` folder must contain `wimboot` and `winpe-client.exe`. The latter is built by `nmake`. WinPE must have a driver for the client's network adapter.

If WinPE cannot find a usable volume, compare its disk and volume lists. A blank disk appears in the disk list without an associated volume. If a disk is missing entirely, check the storage-controller driver. Press Enter in the client utility to scan again.

## Public HTTP folder

Select **Public HTTP**, choose a folder, and click **Start**. Files are available without authentication at `http://<server-ip>:8080/public/`, followed by their path relative to the shared folder.

For example, to download `scripts/setup.ps1` from a server at `192.168.50.1`:

```powershell
Invoke-WebRequest 'http://192.168.50.1:8080/public/scripts/setup.ps1' -OutFile 'setup.ps1'
```

The HTTP share is unauthenticated. Use it only on a trusted, isolated network. To run HTTP without PXE, clear the **PXE** checkbox before starting the server.

## Legacy BIOS clients

If a client hangs after downloading `undionly.kpxe`, select **Native 32-bit iPXE (older PCs)** in **BIOS loader**, restart the server, and try network boot again. This uses iPXE's native network drivers. The log should show `ipxe-i386.pxe` instead of `undionly.kpxe`.

## Prepare a FreeBSD i386 network installation from Windows

Run the preparation script in PowerShell with `xorriso.exe` available on `PATH`:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\prepare-freebsd-i386.ps1 -ServerAddress 10.0.0.2
```

Replace the address with the IPv4 address of the adapter selected in GaspardPXE. The script downloads and verifies the official FreeBSD 14.4 i386 `disc1`. To reuse a local ISO, add `-IsoPath "C:\path\disc1.iso"`. If `xorriso.exe` is not on `PATH`, specify it with `-Xorriso "C:\path\xorriso.exe"`.

1. In GaspardPXE, select **ISO / IMG**, open `build-freebsd-i386\FreeBSD-i386-PXE.iso`, and share `build-freebsd-i386\public` using **Public HTTP**. Start the server.
2. Boot the client in BIOS PXE mode and select **Install**. The installer uses a RAM root and downloads the base and kernel sets from GaspardPXE. During network setup, configure a free IPv4 address in the server's subnet. For a server at `10.0.0.2/8`, for example, use `10.0.0.1` with mask `255.0.0.0`. Leave the gateway and DNS blank on a two-PC network.
3. After installation, boot from disk and connect the client to a network with package-repository access. Run `sh /root/freebsd.sh` as root to install the X40 customization packages.

The installer root uses about 239 MiB; allow at least 512 MiB on the client. Initial loading may take several minutes.

## Native FreeBSD and NetBSD boot

These profiles target x86 clients using legacy BIOS. For a ThinkPad X40, use i386 system files from the same release. If UNDI boot hangs, try **Native 32-bit iPXE (older PCs)**.

### FreeBSD over NFS

To prepare an NFS server automatically, copy `gaspardinstallscripts/freebsd-i386-pxe.sh` to a FreeBSD machine on the PXE network and run it as root:

```sh
sh freebsd-i386-pxe.sh 192.168.50.2 192.168.50.0/24
```

The script downloads and verifies the official FreeBSD 14.4 i386 `disc1`, then prepares a read-only NFS export at `/export/freebsd-i386`. To use a local copy of the ISO, add `-i /path/disc1.iso` before the addresses. Once the X40 boots from this root, run `bsdinstall` from the root console to install FreeBSD to its disk.

For a manually prepared NFS root:

1. Prepare a bootable FreeBSD tree exported over NFS on the same subnet. It must contain the base system, the matching kernel, and `/boot/loader.rc`.
2. Select **FreeBSD (BIOS, NFS)** in **PXE profile** and browse to `boot/pxeboot` from that release.
3. Enter the NFS root in `IPv4:/path` format, such as `192.168.50.2:/export/freebsd`, then start the server. GaspardPXE serves `pxeboot` over HTTP and provides the NFS root through DHCP; your NFS server exports the root filesystem.

See the [FreeBSD Handbook PXE/NFS boot guide](https://docs.freebsd.org/en/books/handbook/advanced-networking/#network-pxe-nfs).

### NetBSD over TFTP

1. Place `pxeboot_ia32.bin` and `netbsd-INSTALL.gz` in the same folder. For NetBSD 10.1 i386, the [boot loader is in `installation/misc`](https://cdn.netbsd.org/pub/NetBSD/NetBSD-10.1/i386/installation/misc/) and the [kernel is in `binary/kernel`](https://cdn.netbsd.org/pub/NetBSD/NetBSD-10.1/i386/binary/kernel/).
2. Select **NetBSD (BIOS, TFTP installation)** and choose `pxeboot_ia32.bin`. iPXE loads the boot loader over HTTP; the NetBSD loader receives the kernel name through DHCP and fetches the kernel over TFTP.
3. In `sysinst`, choose an installation-set source. On an isolated network, you can share the sets through **Public HTTP** and enter that server URL in the installer.

See the NetBSD [`pxeboot(8)` manual page](https://man.netbsd.org/NetBSD-10.1/x86/pxeboot.8).

### ReactOS LiveCD

1. Download a ReactOS x86 LiveCD. From its `loader` directory, copy `freeldr.sys` or `setupldr.sys` next to the ISO.
2. If `ipxe\pxelinux.0` and `ipxe\chain.c32` are missing, run `nmake reactos` to download the official Syslinux archive files.
3. Select **ReactOS (BIOS, LiveCD in RAM)**, choose the ISO, and start the server. iPXE starts PXELINUX, then FreeLoader downloads the LiveCD over TFTP into RAM.

Use a standalone LiveCD image with its system under `/reactos`. Boot CD and hybrid ISO images have a different layout and boot process. The client needs enough RAM for the full ISO and operating system. See [ReactOS downloads](https://reactos.org/getbuilds/).

## Contributing

Contributions are welcome. Open an issue for bugs or feature requests, or submit a pull request. Include the selected profile and relevant log messages when reporting a boot problem; remove any private network details before sharing logs.

## License

GaspardPXE is distributed under the [BSD 2-Clause License](LICENSE).

## GitHub topics

`pxe` · `network-boot` · `ipxe` · `windows` · `os-deployment` · `system-administration` · `sysadmin` · `cybersecurity-lab` · `winpe` · `freebsd` · `netbsd` · `reactos`
