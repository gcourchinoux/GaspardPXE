# GaspardPXE

Serveur PXE avec interface Win32 native pour Windows 10 et 11. Il utilise iPXE pour démarrer une image ISO ou IMG depuis le réseau, sans la copier en mémoire sur le serveur.

## Compilation

Ouvrez l'invite **x64 Native Tools Command Prompt for Visual Studio** avec MSVC et le SDK Windows, puis lancez les commandes suivantes dans ce dossier.

```bat
nmake
nmake ipxe
GaspardPXE.exe
```

La cible `ipxe` télécharge les chargeurs provenant du [dépôt officiel iPXE](https://boot.ipxe.org/). Pour déplacer l'application, gardez le dossier `ipxe` à côté de l'exécutable. La cible `nmake format` applique le fichier `.clang-format` du projet.

## Aide Windows

Dans l’application, cliquez sur **Aide (F1)** ou appuyez sur **F1** pour ouvrir `GaspardPXE.chm` dans le lecteur Windows `hh.exe`. Le fichier doit rester à côté de l’exécutable.

Si HTML Help Workshop est installé à son emplacement habituel, `nmake` génère aussi l’aide. Pour reconstruire uniquement l’aide, utilisez `nmake help`. Si le compilateur se trouve ailleurs, indiquez son chemin avec `nmake help HHC="C:\chemin\hhc.exe"`.

## Utilisation

1. Connectez le client PXE directement à la carte Ethernet du serveur ou via un switch isolé. Utilisez un segment dédié, sans autre serveur DHCP ni machines avec des adresses statiques susceptibles d'entrer en conflit avec les baux.
2. Attribuez une IPv4 fixe à la carte du serveur, par exemple `192.168.50.1/24`, sans passerelle. Cliquez sur **Actualiser** si la configuration de la carte a changé.
3. Sélectionnez le fichier `.iso` ou `.img` et l'interface physique, puis cliquez sur **Démarrer**.
4. Lancez le démarrage réseau IPv4 sur le client. Le journal affiche les échanges DHCP, les transferts TFTP et l'accès HTTP à l'image. Cliquez sur **Arrêter** pour libérer les ports.

Si le pare-feu bloque les connexions, autorisez l'exécutable sur le réseau dédié. DHCP écoute exclusivement sur UDP 67 à l'adresse de l'interface sélectionnée. TFTP utilise UDP 69 et un port UDP dynamique pour les transferts. HTTP écoute sur TCP 8080 sur l'adresse sélectionnée.

Si le journal indique `DHCP UDP 67 indisponible (10048)`, un service local réserve déjà le port sur l'adresse de l'interface sélectionnée. Pour identifier le processus, exécutez `Get-NetUDPEndpoint -LocalPort 67 | Select-Object LocalAddress, OwningProcess`, puis recherchez le PID dans les services avec `Get-CimInstance Win32_Service | Where-Object ProcessId -eq <PID> | Select-Object Name, DisplayName`.

Le profil **Image ISO / IMG** utilise [iPXE sanboot](https://ipxe.org/cmd/sanboot) via HTTP. Les chargeurs fournis couvrent BIOS x86 et UEFI x64 avec Secure Boot désactivé.

## Installation Windows x64 (ISO)

1. Choisissez **Installation Windows x64 (ISO)** dans **Profil PXE** et ouvrez l'ISO Windows avec **Parcourir…**. Le serveur lit directement les fichiers contigus `sources\boot.wim` et `sources\install.wim` ou `sources\install.esd` dans une ISO UDF à partition physique unique.
2. Cliquez sur **Démarrer** et lancez le démarrage réseau IPv4 du client x64. Pour Windows 11, utilisez l'UEFI. Le profil fournit aussi les baux DHCP à WinPE sur l'interface sélectionnée. [iPXE wimboot](https://ipxe.org/wimboot) charge WinPE via HTTP.
3. Dans WinPE, saisissez la lettre d'un volume NTFS qui restera accessible pendant l'installation, par exemple un disque USB. Prévoyez assez de place pour l'image d'installation. Le client télécharge cette image puis lance Windows Setup avec [/InstallFrom](https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/windows-setup-command-line-options?view=windows-11#installfrom).
4. Choisissez le disque cible dans Windows Setup. Conservez le volume qui contient l'image jusqu'à la fin de l'installation. Vous pourrez ensuite supprimer le fichier `GaspardPXE-*.wim` ou `GaspardPXE-*.esd` créé sur ce volume.

Le dossier `ipxe` doit contenir `wimboot` (téléchargé par `nmake ipxe`) et `winpe-client.exe` (compilé par `nmake`). WinPE doit disposer du pilote de la carte réseau du client.

Si WinPE ne trouve aucun volume utilisable, comparez les listes de disques et de volumes affichées. Un disque vierge apparaît dans la première liste sans volume associé. Si le disque manque dans la première liste, vérifiez le pilote du contrôleur de stockage. Appuyez sur Entrée pour relancer la détection.

## Dossier public HTTP

Cochez **HTTP public**, cliquez sur **Dossier…** et choisissez le répertoire à publier. Puis cliquez sur **Démarrer**. Le journal indique l'adresse du partage. Les fichiers sont accessibles sans authentification depuis le réseau à cette adresse, en ajoutant leur chemin relatif après `/public/`.

Par exemple, si le dossier contient `scripts/setup.ps1`, téléchargez-le depuis le poste installé avec PowerShell.

```powershell
Invoke-WebRequest 'http://192.168.50.1:8080/public/scripts/setup.ps1' -OutFile 'setup.ps1'
```

Pour servir uniquement ces ressources, décochez **PXE** avant de démarrer. Pour passer du mode combiné au mode HTTP seul, cliquez sur **Arrêter**, décochez **PXE** et redémarrez le service HTTP. Chaque fichier se télécharge par son URL directe.

### Anciens PC en mode BIOS

Si le démarrage se bloque après le transfert de `undionly.kpxe`, sélectionnez **iPXE natif 32 bits (anciens PC)** dans **Chargeur BIOS**, puis redémarrez le serveur et relancez le démarrage réseau du client. Cette option charge les pilotes réseau natifs d'iPXE. Le journal doit afficher `ipxe-i386.pxe` au lieu de `undionly.kpxe`. Si le BIOS signale une erreur, relevez le message affiché sur le client et les dernières lignes du journal.

## Préparer l’installation FreeBSD i386 depuis Windows

Dans PowerShell, depuis le dossier du projet, avec `xorriso.exe` dans le PATH.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\prepare-freebsd-i386.ps1 -ServerAddress 10.0.0.2
```

Remplacez l’adresse par l’IPv4 de la carte sélectionnée dans GaspardPXE. Le script télécharge et vérifie le **disc1 FreeBSD 14.4 i386** officiel. Ajoutez `-IsoPath "C:\chemin\disc1.iso"` pour réutiliser le même disc1 déjà téléchargé. Si xorriso est installé ailleurs, utilisez `-Xorriso "C:\chemin\xorriso.exe"`.

1. Dans GaspardPXE, sélectionnez **Image ISO / IMG**, ouvrez `build-freebsd-i386\FreeBSD-i386-PXE.iso` et publiez `build-freebsd-i386\public` via **HTTP public**. Démarrez le serveur.
2. Démarrez le client en PXE BIOS et choisissez **Install**. Le noyau utilise une racine en RAM et récupère les sets de base et du noyau auprès de GaspardPXE. Lors de la configuration réseau de l’installateur, sur un réseau isolé, choisissez l’interface Ethernet, refusez DHCP et IPv6 et saisissez une IPv4 libre dans le sous-réseau du serveur. Par exemple, pour un serveur `10.0.0.2/8`, utilisez `10.0.0.1` avec le masque `255.0.0.0`. Laissez la passerelle et le DNS vides si le réseau ne contient que ces deux machines.
3. Après l’installation, redémarrez sur le disque. Connectez la machine à un réseau ayant accès aux dépôts de paquets, puis exécutez `sh /root/freebsd.sh` en root. L’installateur a déjà copié le script sur le système installé. Ce dernier demande le nom d’utilisateur et installe les paquets de personnalisation du X40.

La racine de l'installateur occupe environ 239 Mio. Prévoyez au moins 512 Mio sur le client. Le chargement initial peut prendre plusieurs minutes. La préparation et le service des fichiers se font sur Windows. Le profil **FreeBSD (BIOS, NFS)** ci-dessous correspond à une autre méthode, destinée aux installations disposant d’un serveur NFS.

## Démarrage natif FreeBSD et NetBSD

Ces profils ciblent les clients x86 en mode BIOS. Sur un ThinkPad X40, choisissez des fichiers système **i386** de la même version. Si le chargeur UNDI bloque, sélectionnez **iPXE natif 32 bits (anciens PC)**.

### FreeBSD

Pour préparer automatiquement le serveur NFS, copiez `gaspardinstallscripts/freebsd-i386-pxe.sh` sur une machine FreeBSD du réseau PXE et lancez-le en root.

```sh
sh freebsd-i386-pxe.sh 192.168.50.2 192.168.50.0/24
```

Le script télécharge le **disc1 FreeBSD 14.4 i386**, vérifie sa somme SHA-256 et prépare un export NFS en lecture seule sous `/export/freebsd-i386`. Pour utiliser une copie locale du même disc1, ajoutez `-i /chemin/disc1.iso` avant les adresses. Une fois le X40 démarré sur cette racine, lancez `bsdinstall` depuis la console root pour installer sur son disque. Les sets proviennent du disc1.

Configuration manuelle ou reprise des valeurs affichées par le script

1. Préparez une arborescence FreeBSD amorçable exportée sur un serveur NFS joignable sur le même sous-réseau. Elle doit contenir le système de base et le noyau de la version cible, ainsi que `/boot/loader.rc`. Pour une installation, préparez dans cette racine les sets et la configuration de `bsdinstall` que vous souhaitez utiliser.
2. Dans **Profil PXE**, choisissez **FreeBSD (BIOS, NFS)**. Avec **Parcourir…**, sélectionnez le fichier `boot/pxeboot` issu de la même version. Vous pouvez copier ce seul fichier sur le PC Windows.
3. Saisissez la **Racine NFS**, par exemple `192.168.50.2:/export/freebsd`, puis démarrez le serveur. iPXE charge `pxeboot` par HTTP et GaspardPXE indique la racine NFS par DHCP. L'export NFS est fourni par votre serveur NFS.

Voir la procédure de [démarrage PXE dans le FreeBSD Handbook](https://docs.freebsd.org/en/books/handbook/advanced-networking/#network-pxe-nfs).

### NetBSD

1. Placez `pxeboot_ia32.bin` et `netbsd-INSTALL.gz` dans le même dossier. Par exemple, pour NetBSD 10.1 i386, le [chargeur est dans installation/misc](https://cdn.netbsd.org/pub/NetBSD/NetBSD-10.1/i386/installation/misc/) et le [noyau dans binary/kernel](https://cdn.netbsd.org/pub/NetBSD/NetBSD-10.1/i386/binary/kernel/).
2. Choisissez **NetBSD (BIOS, installation TFTP)** et sélectionnez `pxeboot_ia32.bin`. iPXE charge ce fichier par HTTP. Le chargeur NetBSD reçoit ensuite le nom du noyau par DHCP et le récupère par TFTP.
3. Dans `sysinst`, choisissez la source des sets d'installation. Si le réseau est isolé, copiez les sets de la même version et architecture dans un dossier servi par **HTTP public**, puis indiquez son adresse dans l'installateur.

Voir [pxeboot(8) dans le manuel NetBSD](https://man.netbsd.org/NetBSD-10.1/x86/pxeboot.8).

### ReactOS

1. Téléchargez un **LiveCD ReactOS x86**. Dans l'ISO, ouvrez le dossier `loader` et copiez `freeldr.sys` ou `setupldr.sys`, selon la version, à côté de l'ISO.
2. Si les fichiers `ipxe/pxelinux.0` et `ipxe/chain.c32` sont absents, lancez `nmake reactos` pour les récupérer depuis l'archive officielle Syslinux.
3. Choisissez **ReactOS (BIOS, LiveCD en RAM)**, sélectionnez l'ISO et démarrez le serveur. iPXE lance PXELINUX, puis FreeLoader télécharge le LiveCD en RAM via TFTP. La machine cliente doit disposer de suffisamment de RAM pour l'ISO complète et le système.

Pour ce profil, prenez une image LiveCD autonome dont le système se trouve dans `/reactos`. Les images Boot CD et les ISO hybrides ont une structure et un parcours d'installation différents. [Images ReactOS](https://reactos.org/getbuilds/)

