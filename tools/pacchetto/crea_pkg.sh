#!/bin/sh
# Compila RFLog e crea il pacchetto per FreeBSD; da lanciare su FreeBSD, anche in una jail senza schermo:
#
#   sh tools/pacchetto/crea_pkg.sh <cartella di compilazione> <cartella di uscita> <versione>
#
# Servono: pkg install qt6-base qt6-base_sqldriver-sqlite (il compilatore è il clang di sistema, xz c'è già).
# Contenuto come nel .deb (crea_deb.sh), sotto /usr/local: lo stesso avvio prepara i database in ~/.local/share/rflog.
set -eu
umask 022

COMPILA=$1
USCITA=$2
VERSIONE=$3
SORGENTI=$(cd "$(dirname "$0")/../.." && pwd)

mkdir -p "$COMPILA" "$USCITA"
(cd "$COMPILA" && qmake6 CONFIG+=release "$SORGENTI/RFLog.pro" && make -j"${LAVORI:-4}")

LAVORO=$(mktemp -d)
trap 'rm -rf "$LAVORO"' EXIT
R=$LAVORO/radice
U=$R/usr/local
mkdir -p "$U/bin" "$U/lib/rflog" "$U/share/rflog" "$U/share/applications" "$U/share/pixmaps" "$U/share/doc/rflog"

install -m 755 "$COMPILA/RFLog" "$U/lib/rflog/RFLog"
strip "$U/lib/rflog/RFLog"
install -m 644 "$SORGENTI/locatori.db.lzma" "$SORGENTI/nominativi.db.lzma" "$U/share/rflog/"
echo "$VERSIONE" > "$U/share/rflog/versione"
install -m 644 "$SORGENTI/antenna_log_trasparente.png" "$U/share/pixmaps/rflog.png"
install -m 644 "$SORGENTI/LICENSE.txt" "$SORGENTI/LICENSE_locatoriDB.txt" "$U/share/doc/rflog/"
# lo stesso avvio di Linux, ma il prefisso qui è /usr/local
sed 's|RFLOG_PREFISSO:-/usr}|RFLOG_PREFISSO:-/usr/local}|' "$SORGENTI/tools/pacchetto/rflog.sh" > "$U/bin/rflog"
grep -q '/usr/local}' "$U/bin/rflog" || { echo "rflog.sh è cambiato: prefisso non trovato" >&2; exit 1; }
chmod 755 "$U/bin/rflog"

cat > "$U/share/applications/rflog.desktop" <<'FINE'
[Desktop Entry]
Type=Application
Name=RFLog
GenericName=Ham radio logbook
GenericName[it]=Log radioamatoriale
GenericName[de]=Amateurfunk-Logbuch
Comment=Amateur radio log with locator maps
Comment[it]=Log dei collegamenti radioamatoriali con le mappe dei locatori
Comment[de]=Amateurfunk-Log mit Locator-Karten
Exec=/usr/local/bin/rflog
Icon=rflog
Terminal=false
Categories=HamRadio;Network;Qt;
Keywords=ham;radio;log;qso;locator;maidenhead;adif;edi;
FINE

{
cat <<FINE
name: rflog
version: "$VERSIONE"
origin: comms/rflog
comment: "Amateur radio logbook with offline locator maps"
desc: "RFLog keeps the log of amateur radio contacts and shows every QSO on a map: geographic, political, by country, region, province and municipality. It works without Internet: callsigns, locators and maps are in local databases. Imports ADIF and EDI logs, exports ADIF, computes distance, bearing, CQ and ITU zones."
maintainer: "Tommaso Moro (IN3KGW)"
www: "https://www.in3kgw.it/rflog.html"
prefix: /usr/local
categories: [comms, hamradio]
licenselogic: single
licenses: [BSD3CLAUSE]
deps: {
FINE
for d in qt6-base qt6-base_sqldriver-sqlite; do pkg query '  %n: {origin: "%o", version: "%v"}' "$d"; done
echo "}"
} > "$LAVORO/manifesto"
(cd "$R" && find . -type f) | sed 's|^\.||' | sort > "$LAVORO/elenco"
pkg create -M "$LAVORO/manifesto" -p "$LAVORO/elenco" -r "$R" -o "$LAVORO"
cp "$LAVORO/rflog-$VERSIONE.pkg" "$USCITA/rflog_freebsd15_amd64.pkg"
pkg info -F "$USCITA/rflog_freebsd15_amd64.pkg"
ls -la "$USCITA/rflog_freebsd15_amd64.pkg"
