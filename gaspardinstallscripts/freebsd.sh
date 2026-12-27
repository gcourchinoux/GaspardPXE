#!/bin/sh
# =====================================================================
#  ThinkPad X40 - FreeBSD 14.x i386 : Openbox + Wi-Fi + RDP + autologin
#  Look X11 d'époque + sélecteur Wi-Fi GUI
#  Usage (root) :  sh x40-setup.sh
# =====================================================================

# --- Bootstrap de bash (FreeBSD n'a que sh par défaut) ---------------
if [ -z "$BASH_VERSION" ]; then
    command -v bash >/dev/null 2>&1 || {
        env ASSUME_ALWAYS_YES=yes pkg bootstrap -f >/dev/null 2>&1
        pkg install -y bash || { echo "Impossible d'installer bash"; exit 1; }
    }
    exec /usr/local/bin/bash "$0" "$@"
fi

set -u
[ "$(id -u)" -eq 0 ] || { echo "Lancer en root."; exit 1; }

# ------------------------- PARAMÈTRES --------------------------------
TZ_NAME="Europe/Paris"
KBD_BSD="fr.kbd"          # clavier console
KBD_X="fr"                # clavier X11
WIFI_COUNTRY="FR"
WIFI_REGDOMAIN="ETSI"
# Look "grande époque X11"
WP_FG="#2f3f55"           # couleur du motif (root weave)
WP_BG="#6f87a3"           # couleur de fond
ROOT_CURSOR="X_cursor"    # curseur X historique ; mettre left_ptr pour une flèche normale

read -rp "Utilisateur à configurer (créé s'il n'existe pas) : " USERNAME
[ -n "$USERNAME" ] || { echo "Nom vide"; exit 1; }

# ------------------------- UTILISATEUR -------------------------------
if ! id "$USERNAME" >/dev/null 2>&1; then
    pw useradd "$USERNAME" -m -s /bin/sh -G wheel,operator,video \
        || { echo "Création utilisateur échouée"; exit 1; }
    echo "Définis le mot de passe de $USERNAME :"
    passwd "$USERNAME"
fi
for g in wheel operator video; do pw groupmod "$g" -m "$USERNAME" 2>/dev/null; done
HOME_DIR="$(getent passwd "$USERNAME" 2>/dev/null | cut -d: -f6)"
[ -n "$HOME_DIR" ] || HOME_DIR="/home/$USERNAME"

# ------------------------- PAQUETS -----------------------------------
env ASSUME_ALWAYS_YES=yes pkg bootstrap -f >/dev/null 2>&1
pkg update -f

PKGS="
 xorg-server xinit xauth xrandr xset xsetroot xrdb setxkbmap xev xbitmaps
 xf86-video-vesa xf86-input-libinput xf86-input-keyboard xf86-input-mouse
 dbus
 openbox obconf tint2 lxappearance
 xterm lxterminal pcmanfm xclock
 dejavu liberation-fonts-ttf terminus-font font-misc-misc font-adobe-75dpi
 yad
 firefox-esr claws-mail
 abiword gnumeric
 mupdf geany gpicview mpv
 freerdp
 nano htop sudo
"
FAILED=""
for p in $PKGS; do
    pkg install -y "$p" >/dev/null 2>&1 || { pkg install -y "$p" || FAILED="$FAILED $p"; }
done
command -v xfreerdp3 >/dev/null || command -v xfreerdp >/dev/null || pkg install -y freerdp3 || FAILED="$FAILED freerdp(3)"
command -v firefox >/dev/null  || pkg install -y firefox || FAILED="$FAILED firefox"

# ------------------------- SYSTÈME -----------------------------------
loadconf() {  # loadconf clé valeur  -> /boot/loader.conf (sans doublon)
    grep -q "^$1=" /boot/loader.conf 2>/dev/null || echo "$1=\"$2\"" >> /boot/loader.conf
}
addsysctl() { grep -q "^$1" /etc/sysctl.conf 2>/dev/null || echo "$1" >> /etc/sysctl.conf; }

cp "/usr/share/zoneinfo/$TZ_NAME" /etc/localtime 2>/dev/null
sysrc keymap="$KBD_BSD"
sysrc dbus_enable="YES"
sysrc powerd_enable="YES"
sysrc powerd_flags="-a hiadaptive -b adaptive"
sysrc ntpd_enable="YES"
sysrc ntpd_sync_on_start="YES"
sysrc clear_tmp_enable="YES"

loadconf acpi_ibm_load YES        # touches ThinkPad
loadconf snd_ich_load YES         # son AC97 de l'X40
loadconf coretemp_load YES
loadconf autoboot_delay 2
addsysctl 'kern.evdev.rcpt_mask=6'
addsysctl 'hw.snd.default_unit=0'

# ------------------------- WI-FI : DRIVER ----------------------------
PCI="$(pciconf -lv 2>/dev/null | tr 'A-Z' '[a-z]')"
WDRV=""; WMODS=""
case "$PCI" in
  *2915abg*|*2200bg*|*2225bg*) WDRV="iwi"; WMODS="if_iwi iwi_bss iwi_ibss iwi_monitor" ;;
  *3945abg*|*"wireless 3945"*) WDRV="wpi"; WMODS="if_wpi wpi3945fw" ;;
  *"wireless 2100"*)           WDRV="ipw"; WMODS="if_ipw ipw_bss" ;;
  *atheros*|*ar5*)             WDRV="ath"; WMODS="if_ath if_ath_pci" ;;
esac
if [ -z "$WDRV" ]; then
    WDRV="iwi"; WMODS="if_iwi iwi_bss iwi_ibss iwi_monitor"
    echo "!! Carte Wi-Fi non reconnue, hypothèse iwi (vérifie : pciconf -lv | grep -B3 network)"
fi

# Licence Intel + chargement au boot ET tout de suite (pour scanner)
case "$WDRV" in iwi|wpi|ipw)
    loadconf "legal.intel_${WDRV}.license_ack" 1
    kenv "legal.intel_${WDRV}.license_ack=1" >/dev/null 2>&1 ;;
esac
for m in $WMODS; do
    loadconf "${m}_load" YES
    kldload -n "$m" >/dev/null 2>&1
done

sysrc wlans_${WDRV}0="wlan0"
sysrc create_args_wlan0="country $WIFI_COUNTRY regdomain $WIFI_REGDOMAIN"
sysrc ifconfig_wlan0="WPA DHCP"

# ------------------------- WI-FI : CHOIX INTERACTIF ------------------
SSIDS=(); SIGS=(); SECS=()

scan_wifi() {
    SSIDS=(); SIGS=(); SECS=()
    echo "Scan des réseaux Wi-Fi (6 s)..."
    ifconfig wlan0 up >/dev/null 2>&1
    ifconfig wlan0 scan >/dev/null 2>&1
    sleep 6
    local line ssid rest sig sec i dup
    while IFS= read -r line; do
        ssid="$(printf '%s' "$line" | cut -c1-32 | sed 's/[[:space:]]*$//')"
        [ -n "$ssid" ] || continue
        dup=0
        for i in "${SSIDS[@]:-}"; do [ "$i" = "$ssid" ] && dup=1; done
        [ "$dup" -eq 1 ] && continue
        rest="$(printf '%s' "$line" | cut -c34-)"
        sig="$(printf '%s' "$rest" | awk '{print $4}')"
        case "$rest" in
            *RSN*|*WPA*) sec="WPA" ;;
            *" EP"*|*" P "*) sec="WEP?" ;;
            *) sec="ouvert" ;;
        esac
        SSIDS+=("$ssid"); SIGS+=("$sig"); SECS+=("$sec")
    done < <(ifconfig wlan0 list scan 2>/dev/null | tail -n +2)
}

# crée wlan0 si besoin
if ! ifconfig wlan0 >/dev/null 2>&1; then
    PHY="$(ifconfig -l | tr ' ' '\n' | grep "^${WDRV}[0-9]" | head -1)"
    if [ -n "$PHY" ]; then
        ifconfig wlan0 create wlandev "$PHY" country "$WIFI_COUNTRY" regdomain "$WIFI_REGDOMAIN" >/dev/null 2>&1
    fi
fi

WIFI_SSID=""; WIFI_PSK=""
if ifconfig wlan0 >/dev/null 2>&1; then
    scan_wifi
    while :; do
        echo
        echo "=== Réseaux Wi-Fi détectés ==="
        if [ "${#SSIDS[@]}" -eq 0 ]; then
            echo "  (aucun réseau trouvé)"
        else
            for i in "${!SSIDS[@]}"; do
                printf "  %2d) %-32s  signal %-8s %s\n" "$((i+1))" "${SSIDS[$i]}" "${SIGS[$i]}" "${SECS[$i]}"
            done
        fi
        echo "   r) rescanner    m) saisir le SSID à la main"
        read -rp "Ton choix : " CH
        case "$CH" in
            r|R) scan_wifi ;;
            m|M) read -rp "SSID : " WIFI_SSID; break ;;
            ''|*[!0-9]*) echo "Choix invalide." ;;
            *) if [ "$CH" -ge 1 ] && [ "$CH" -le "${#SSIDS[@]}" ]; then
                   WIFI_SSID="${SSIDS[$((CH-1))]}"; break
               else echo "Numéro hors liste."; fi ;;
        esac
    done
else
    echo "!! wlan0 n'a pas pu être créée maintenant (le driver se chargera au prochain boot)."
    read -rp "SSID Wi-Fi à configurer manuellement : " WIFI_SSID
fi

[ -n "$WIFI_SSID" ] || { echo "SSID vide"; exit 1; }
read -rsp "Mot de passe de « $WIFI_SSID » (vide = réseau ouvert) : " WIFI_PSK; echo

{
    echo "ctrl_interface=/var/run/wpa_supplicant"
    echo "ctrl_interface_group=wheel"
    echo "update_config=1"
    echo
    if [ -z "$WIFI_PSK" ]; then
        printf 'network={\n\tssid="%s"\n\tkey_mgmt=NONE\n\tscan_ssid=1\n}\n' "$WIFI_SSID"
    elif [ "${#WIFI_PSK}" -ge 8 ] && [ "${#WIFI_PSK}" -le 63 ] && command -v wpa_passphrase >/dev/null; then
        wpa_passphrase "$WIFI_SSID" "$WIFI_PSK" | grep -v '#psk'
    else
        printf 'network={\n\tssid="%s"\n\tpsk="%s"\n\tkey_mgmt=WPA-PSK\n\tscan_ssid=1\n}\n' "$WIFI_SSID" "$WIFI_PSK"
    fi
} > /etc/wpa_supplicant.conf
chmod 600 /etc/wpa_supplicant.conf

# ------------------------- OUTIL GUI WI-FI ---------------------------
cat > /usr/local/bin/wifi-select <<'EOF'
#!/bin/sh
# Sélecteur Wi-Fi graphique (yad + wpa_cli) - sans root (utilisateur du groupe wheel)
IF=wlan0
CLI="wpa_cli -i $IF"
T="Wi-Fi"
TAB="$(printf '\t')"

if ! $CLI status >/dev/null 2>&1; then
    yad --title="$T" --center --no-markup --button=OK --error \
        --text="wpa_supplicant ne répond pas sur $IF.
Vérifie que tu es dans le groupe wheel et que $IF est active."
    exit 1
fi

while :; do
    yad --title="$T" --center --width=260 --no-buttons --timeout=4 \
        --text="Recherche des réseaux Wi-Fi…" &
    $CLI scan >/dev/null 2>&1
    sleep 4
    wait

    SEL=$($CLI scan_results | tail -n +2 | sort -t "$TAB" -k3,3 -nr | awk -F'\t' '
        $5!="" && !seen[$5]++ {
            s="ouvert"
            if ($4 ~ /WPA|RSN/) s="WPA"; else if ($4 ~ /WEP/) s="WEP"
            print $5; print $3 " dBm"; print s
        }' | yad --title="$T" --center --width=440 --height=340 --no-markup \
            --list --text="Choisis un réseau :" \
            --column="Réseau" --column="Signal" --column="Sécurité" \
            --print-column=1 --separator="" \
            --button="Rescanner:2" --button="Annuler:1" --button="Connecter:0")
    RC=$?
    case $RC in 2) continue ;; 0) break ;; *) exit 0 ;; esac
done
SEL="${SEL%|}"
[ -n "$SEL" ] || exit 0

FLAGS=$($CLI scan_results | awk -F'\t' -v s="$SEL" '$5==s {print $4; exit}')
NEEDPW=0
case "$FLAGS" in *WPA*|*RSN*|*WEP*) NEEDPW=1 ;; esac

PSK=""
if [ "$NEEDPW" -eq 1 ]; then
    PSK=$(yad --title="$T" --center --no-markup --entry --hide-text \
        --text="Mot de passe pour « $SEL » :") || exit 0
    PSK="${PSK%|}"
    if [ "${#PSK}" -lt 8 ] || [ "${#PSK}" -gt 63 ]; then
        yad --title="$T" --center --no-markup --button=OK --error \
            --text="Le mot de passe WPA doit faire entre 8 et 63 caractères."
        exit 1
    fi
fi

# supprimer une ancienne entrée du même SSID
for o in $($CLI list_networks | awk -F'\t' -v s="$SEL" 'NR>1 && $2==s {print $1}'); do
    $CLI remove_network "$o" >/dev/null
done

ID=$($CLI add_network | tail -n1)
$CLI set_network "$ID" ssid "\"$SEL\"" >/dev/null
$CLI set_network "$ID" scan_ssid 1 >/dev/null
$CLI set_network "$ID" priority 10 >/dev/null
if [ "$NEEDPW" -eq 1 ]; then
    $CLI set_network "$ID" psk "\"$PSK\"" >/dev/null
else
    $CLI set_network "$ID" key_mgmt NONE >/dev/null
fi
$CLI enable_network "$ID" >/dev/null
$CLI select_network "$ID" >/dev/null

yad --title="$T" --center --width=260 --no-buttons --timeout=25 --no-markup \
    --text="Connexion à « $SEL »…" &
YPID=$!
OK=0; n=0
while [ $n -lt 25 ]; do
    if $CLI status | grep -q '^wpa_state=COMPLETED'; then OK=1; break; fi
    sleep 1; n=$((n+1))
done
IP=""
if [ $OK -eq 1 ]; then
    n=0
    while [ $n -lt 12 ]; do
        IP=$(ifconfig $IF inet 2>/dev/null | awk '/inet /{print $2; exit}')
        [ -n "$IP" ] && break
        sleep 1; n=$((n+1))
    done
fi
kill $YPID 2>/dev/null

if [ $OK -eq 1 ]; then
    $CLI enable_network all >/dev/null
    $CLI save_config >/dev/null
    yad --title="$T" --center --no-markup --button=OK --info \
        --text="Connecté à « $SEL ».
Adresse IP : ${IP:-en attente du DHCP}"
else
    $CLI remove_network "$ID" >/dev/null
    $CLI save_config >/dev/null
    yad --title="$T" --center --no-markup --button=OK --error \
        --text="Échec de connexion à « $SEL » (mot de passe incorrect ou signal trop faible)."
    exit 1
fi
EOF
chmod 755 /usr/local/bin/wifi-select

# ------------------------- XORG --------------------------------------
mkdir -p /usr/local/etc/X11/xorg.conf.d
cat > /usr/local/etc/X11/xorg.conf.d/10-video.conf <<'EOF'
Section "Device"
    Identifier "Card0"
    Driver     "vesa"
EndSection
Section "Screen"
    Identifier "Screen0"
    Device     "Card0"
    DefaultDepth 24
    SubSection "Display"
        Depth 24
        Modes "1024x768"
    EndSubSection
EndSection
EOF
cat > /usr/local/etc/X11/xorg.conf.d/20-keyboard.conf <<EOF
Section "InputClass"
    Identifier "kbd"
    MatchIsKeyboard "on"
    Option "XkbLayout" "$KBD_X"
EndSection
EOF
cat > /usr/local/etc/X11/xorg.conf.d/30-touchpad.conf <<'EOF'
Section "InputClass"
    Identifier "pointer"
    MatchIsPointer "on"
    Driver "libinput"
    Option "Tapping" "on"
    Option "NaturalScrolling" "off"
    Option "ScrollMethod" "button"
    Option "ScrollButton" "2"
EndSection
EOF

# ------------------------- HELPER RDP --------------------------------
cat > /usr/local/bin/rdp <<'EOF'
#!/bin/sh
# Client RDP simple pour serveurs du réseau local
BIN="$(command -v xfreerdp3 || command -v xfreerdp)"
[ -n "$BIN" ] || { echo "FreeRDP non installé"; read x; exit 1; }
LAST="$HOME/.rdp_last"
[ -f "$LAST" ] && . "$LAST"
printf "Serveur [%s] : " "${H:-}"; read h; H="${h:-${H:-}}"
printf "Utilisateur [%s] : " "${U:-}"; read u; U="${u:-${U:-}}"
printf "Domaine (vide si aucun) : "; read D
printf "Mot de passe : "; stty -echo; read P; stty echo; echo
printf "H=%s\nU=%s\n" "$H" "$U" > "$LAST"
case "$BIN" in
  *3) CERT="/cert:tofu"; EXTRA="/gfx" ;;
  *)  CERT="/cert:ignore"; EXTRA="" ;;
esac
DOM=""; [ -n "$D" ] && DOM="/d:$D"
exec "$BIN" /v:"$H" /u:"$U" /p:"$P" $DOM $CERT +clipboard +fonts \
     /size:1024x740 /dynamic-resolution -wallpaper -themes $EXTRA
EOF
chmod 755 /usr/local/bin/rdp

# ------------------------- CONFIG UTILISATEUR ------------------------
UH="$HOME_DIR"
mkdir -p "$UH/.config/openbox" "$UH/.config/tint2" "$UH/.xbm"
cp /usr/local/etc/xdg/openbox/rc.xml "$UH/.config/openbox/" 2>/dev/null

# --- Fond d'écran "root weave" de la grande époque X11 ---
cat > "$UH/.xbm/root_weave.xbm" <<'EOF'
#define root_weave_width 4
#define root_weave_height 4
static char root_weave_bits[] = {
   0x0b, 0x0d, 0x0e, 0x07};
EOF
cat > "$UH/.xroot" <<EOF
#!/bin/sh
xsetroot -cursor_name $ROOT_CURSOR -bitmap "\$HOME/.xbm/root_weave.xbm" -fg '$WP_FG' -bg '$WP_BG'
EOF
chmod +x "$UH/.xroot"

# --- xterm façon années 90 : noir sur blanc, police fixed ---
cat > "$UH/.Xresources" <<'EOF'
XTerm*font:            fixed
XTerm*background:      white
XTerm*foreground:      black
XTerm*cursorColor:     black
XTerm*scrollBar:       true
XTerm*rightScrollBar:  true
XTerm*saveLines:       2000
XTerm*utf8:            1
XTerm*selectToClipboard: true
XClock*update:         1
EOF

cat > "$UH/.xinitrc" <<'EOF'
#!/bin/sh
xrdb -merge "$HOME/.Xresources"
xset b off
"$HOME/.xroot"
exec openbox-session
EOF
chmod +x "$UH/.xinitrc"

cat > "$UH/.config/openbox/autostart" <<'EOF'
"$HOME/.xroot" &
tint2 &
xclock -geometry 110x110-8+8 &
EOF

cat > "$UH/.config/openbox/menu.xml" <<'EOF'
<?xml version="1.0" encoding="UTF-8"?>
<openbox_menu xmlns="http://openbox.org/3.4/menu">
<menu id="root-menu" label="Menu">
  <item label="Terminal (xterm)"><action name="Execute"><command>xterm</command></action></item>
  <item label="Navigateur (Firefox)"><action name="Execute"><command>firefox</command></action></item>
  <item label="Wi-Fi"><action name="Execute"><command>wifi-select</command></action></item>
  <item label="Bureau à distance (RDP)"><action name="Execute"><command>xterm -geometry 60x12 -e rdp</command></action></item>
  <item label="Fichiers"><action name="Execute"><command>pcmanfm</command></action></item>
  <item label="Courrier"><action name="Execute"><command>claws-mail</command></action></item>
  <menu id="bureautique" label="Bureautique">
    <item label="Traitement de texte"><action name="Execute"><command>abiword</command></action></item>
    <item label="Tableur"><action name="Execute"><command>gnumeric</command></action></item>
    <item label="Éditeur"><action name="Execute"><command>geany</command></action></item>
    <item label="PDF"><action name="Execute"><command>mupdf</command></action></item>
  </menu>
  <menu id="media" label="Multimédia">
    <item label="Lecteur vidéo"><action name="Execute"><command>mpv --player-operation-mode=pseudo-gui</command></action></item>
    <item label="Visionneuse images"><action name="Execute"><command>gpicview</command></action></item>
  </menu>
  <separator/>
  <item label="Configuration Openbox"><action name="Execute"><command>obconf</command></action></item>
  <item label="Quitter la session"><action name="Exit"><prompt>yes</prompt></action></item>
  <item label="Éteindre"><action name="Execute"><command>sudo shutdown -p now</command></action></item>
  <item label="Redémarrer"><action name="Execute"><command>sudo shutdown -r now</command></action></item>
</menu>
</openbox_menu>
EOF

cat > "$UH/.config/tint2/tint2rc" <<'EOF'
panel_items = TSC
panel_size = 100% 24
panel_position = bottom center horizontal
panel_background_id = 0
taskbar_mode = single_desktop
task_text = 1
task_maximum_size = 160 24
systray_padding = 4 2 4
time1_format = %H:%M
time2_format = %a %d %b
clock_font_color = #ffffff 100
rounded = 0
border_width = 0
background_color = #2b303b 100
EOF

# --- Autologin console + startx automatique ---
cat > "$UH/.bash_profile" <<'EOF'
[ -f ~/.bashrc ] && . ~/.bashrc
if [ -z "${DISPLAY:-}" ] && [ "$(tty)" = "/dev/ttyv0" ]; then
    exec startx -- -nolisten tcp
fi
EOF
echo 'PS1="\u@\h:\w\$ "' > "$UH/.bashrc"
chown -R "$USERNAME" "$UH"
chpass -s /usr/local/bin/bash "$USERNAME"

# sudo (shutdown/reboot sans mot de passe pour l'utilisateur)
mkdir -p /usr/local/etc/sudoers.d
cat > /usr/local/etc/sudoers.d/wheel <<EOF
%wheel ALL=(ALL:ALL) ALL
$USERNAME ALL=(ALL) NOPASSWD: /sbin/shutdown
EOF
chmod 440 /usr/local/etc/sudoers.d/wheel

# gettytab : autologin
grep -q "^al\.$USERNAME" /etc/gettytab || cat >> /etc/gettytab <<EOF

al.$USERNAME:\\
	:al=$USERNAME:tc=Pc:
EOF
sed -i '' "s|^ttyv0.*|ttyv0	\"/usr/libexec/getty al.$USERNAME\"	xterm	onifexists secure|" /etc/ttys

# ------------------------- FIN ---------------------------------------
echo
echo "=============================================================="
echo " Installation terminée."
[ -n "$FAILED" ] && echo " Paquets non installés :$FAILED"
echo " Wi-Fi   : wlan0 (driver $WDRV), réseau initial '$WIFI_SSID'"
echo " Changer : clic droit sur le bureau > Wi-Fi  (ou commande: wifi-select)"
echo " RDP     : clic droit > Bureau à distance (ou commande: rdp)"
echo " Boot    : autologin de $USERNAME -> startx -> Openbox"
echo " Redémarre avec : reboot"
echo "=============================================================="