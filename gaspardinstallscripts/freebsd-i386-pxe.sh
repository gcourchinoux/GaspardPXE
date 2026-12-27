#!/bin/sh
# Prepare a FreeBSD i386 NFS root for the GaspardPXE FreeBSD BIOS profile.
set -eu
umask 022

usage()
{
    printf 'Usage: %s [-i disc1.iso] [-d /export/freebsd-i386] IP_NFS RESEAU/CIDR\n' "$0"
}
fail()
{
    printf '%s\n' "$*" >&2
    exit 1
}

release=14.4
root=/export/freebsd-i386
iso=
while getopts 'i:d:h' opt; do
    case "$opt" in
        i) iso=$OPTARG ;;
        d) root=$OPTARG ;;
        h) usage; exit 0 ;;
        *) usage >&2; exit 1 ;;
    esac
done
shift "$((OPTIND - 1))"
[ "$#" -eq 2 ] || { usage >&2; exit 1; }
server=$1
network=$2

[ "$(uname -s)" = FreeBSD ] || fail 'Executez ce script sur le serveur NFS FreeBSD.'
[ "$(id -u)" -eq 0 ] || fail 'Executez ce script en root.'
case "$root" in /*) ;; *) fail 'Le dossier exporte doit etre un chemin absolu.' ;; esac
case "$root" in *[!A-Za-z0-9/_.-]*|*/../*|*/..|*/./*|*/.|*/|*//*)
    fail 'Choisissez un chemin simple, sans espaces ni composants . ou .. .' ;;
esac

awk -v ip="$server" -v cidr="$network" '
    function ipv4(s, parts, i, value) {
        if (split(s, parts, "[.]") != 4) return -1
        for (i = 1; i <= 4; i++) {
            if (parts[i] !~ /^(0|[1-9][0-9]*)$/ || parts[i] > 255) return -1
            value = value * 256 + parts[i]
        }
        return value
    }
    BEGIN {
        if (split(cidr, c, "/") != 2 || c[2] !~ /^[1-9][0-9]*$/ || c[2] > 30) exit 1
        size = 2 ^ (32 - c[2])
        host = ipv4(ip)
        start = ipv4(c[1])
        if (host < 0 || start < 0 || start % size || host <= start || host >= start + size - 1) exit 1
    }
' </dev/null || fail 'Indiquez une IPv4 NFS et le sous-reseau IPv4 correspondant, par exemple 192.168.50.2 192.168.50.0/24.'
ifconfig -a | awk -v ip="$server" '$1 == "inet" && $2 == ip { found = 1 } END { exit !found }' ||
    fail "L'adresse $server doit d'abord etre configuree sur ce serveur."

parent=$(dirname -- "$root")
mkdir -p -- "$parent"
parent=$(realpath "$parent")
root="$parent/$(basename -- "$root")"
case "$root" in *[!A-Za-z0-9/_.-]*) fail 'Le chemin resolu contient des caracteres non pris en charge.' ;; esac
[ "${#root}" -le 239 ] || fail 'Le chemin est trop long pour la racine DHCP.'
lock="$root.gaspard-lock"
mkdir -- "$lock" || fail "Preparation deja en cours ou verrou existant : $lock"

work=
device=
mounted=no
cleanup()
{
    if [ "$mounted" = yes ]; then
        umount "$work/cd" || return
    fi
    if [ -n "$device" ]; then
        mdconfig -d -u "${device#md}" || return
    fi
    if [ -n "$work" ]; then
        rm -rf -- "$work"
    fi
    rmdir -- "$lock"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
metadata="FreeBSD-$release-i386 $server"
if [ -e "$root" ] || [ -L "$root" ]; then
    [ ! -L "$root" ] && [ -f "$root/.gaspard-pxe" ] &&
        [ "$(cat "$root/.gaspard-pxe")" = "$metadata" ] &&
        [ -f "$root/boot/pxeboot" ] && [ -f "$root/boot/kernel/kernel" ] ||
        fail "Le dossier existe deja et ne correspond pas a cette configuration : $root"
else
    work=$(mktemp -d "$parent/.gaspard-freebsd.XXXXXXXX")
    media="FreeBSD-$release-RELEASE-i386-disc1.iso"
    official="https://download.freebsd.org/releases/i386/i386/ISO-IMAGES/$release"

    fetch -o "$work/checksums" "$official/CHECKSUM.SHA256-FreeBSD-$release-RELEASE-i386"
    expected=$(awk -v image="($media)" '$1 == "SHA256" && $2 == image && $3 == "=" { print $4; exit }' "$work/checksums")
    [ "${#expected}" -eq 64 ] || fail "Somme officielle introuvable pour $media."
    if [ -z "$iso" ]; then
        iso="$work/$media"
        fetch -o "$iso" "$official/$media"
    else
        iso=$(realpath "$iso")
    fi
    [ "$(sha256 -q "$iso")" = "$expected" ] ||
        fail "ISO incorrecte : utilisez le disc1 officiel FreeBSD $release i386."

    mkdir "$work/cd" "$work/root"
    device=$(mdconfig -a -t vnode -o readonly -f "$iso")
    mount -t cd9660 -o ro "/dev/$device" "$work/cd"
    mounted=yes
    stage="$work/root"
    sets="$work/cd/usr/freebsd-dist"
    for set in base kernel; do
        [ -f "$sets/$set.txz" ] || fail "Archive manquante : $set.txz"
        tar --no-fflags -xpf "$sets/$set.txz" -C "$stage"
    done
    mkdir -p "$stage/usr/freebsd-dist" "$stage/conf/base/etc" "$stage/conf/base/var"
    cp "$sets/"*.txz "$sets/MANIFEST" "$stage/usr/freebsd-dist/"
    if [ ! -f "$stage/boot/pxeboot" ]; then
        cp "$work/cd/boot/pxeboot" "$stage/boot/pxeboot"
    fi
    umount "$work/cd"
    mounted=no
    mdconfig -d -u "${device#md}"
    device=

    printf '%s:%s / nfs ro 0 0\ntmpfs /tmp tmpfs rw,mode=1777 0 0\n' "$server" "$root" > "$stage/etc/fstab"
    printf 'vfs.root.mountfrom="nfs:%s:%s"\nvfs.root.mountfrom.options="ro"\n' "$server" "$root" >> "$stage/boot/loader.conf"
    printf '32768\n' > "$stage/conf/base/etc/md_size"
    printf '65536\n' > "$stage/conf/base/var/md_size"
    tar -czf "$stage/conf/base/etc.cpio.gz" --format cpio -C "$stage" etc
    tar -czf "$stage/conf/base/var.cpio.gz" --format cpio -C "$stage" var
    printf '%s\n' "$metadata" > "$stage/.gaspard-pxe"
    mv -h -- "$stage" "$root"
fi

export_line="$root -ro -maproot=root -network=$network"
if [ -f /etc/exports ] && grep -Fxq -- "$export_line" /etc/exports; then
    :
elif [ -f /etc/exports ] && awk -v root="$root" '$1 == root { found=1 } END { exit !found }' /etc/exports; then
    fail "Un export existe deja pour $root. Verifiez /etc/exports."
else
    printf '\n%s\n' "$export_line" >> /etc/exports
fi
sysrc nfs_server_enable=YES rpcbind_enable=YES >/dev/null
if service nfsd status >/dev/null 2>&1; then
    service mountd reload
else
    service nfsd start
fi
rpcinfo -u "$server" 100003 3 >/dev/null 2>&1 ||
    fail 'NFSv3/UDP indisponible. Verifiez nfs_server_flags et la configuration du pare-feu.'
showmount -e "$server" | awk -v root="$root" '$1 == root { found=1 } END { exit !found }' ||
    fail "mountd ne publie pas $root. Verifiez /etc/exports et les messages de mountd."

printf '\nRacine NFS dans GaspardPXE : %s:%s\n' "$server" "$root"
printf 'Copiez %s/boot/pxeboot sur le PC Windows et selectionnez-le dans le profil FreeBSD.\n' "$root"
printf 'Sur le client PXE, connectez-vous en root a la console et lancez bsdinstall.\n'
