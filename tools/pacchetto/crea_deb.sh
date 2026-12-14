#!/bin/sh
# Crea il pacchetto Debian di RFLog da un eseguibile già compilato.
#
#   tools/pacchetto/crea_deb.sh <eseguibile RFLog> <amd64|arm64> <cartella di uscita> [versione]
#
# La versione di default è la data dell'ultimo commit (2026.12.14). Le dipendenze sono quelle di
# Debian 13 (Qt 6.8): il pacchetto va su Debian 13 e derivate (Raspberry Pi OS trixie...).
#
# Contenuto:
#   /usr/bin/rflog                      avvio: prepara i database nella cartella dell'utente
#   /usr/lib/rflog/RFLog                il programma
#   /usr/share/rflog/*.db.lzma          i due database compressi
#   /usr/share/applications/rflog.desktop, icona, copyright
#
# RFLog apre i database (e crea il log RFLog.db) nella cartella corrente, e scrive anche in
# locatori.db (colori, "Mio DB"): per questo l'avvio lavora in ~/.local/share/rflog.
set -eu

ESEGUIBILE=$1
ARCH=$2
USCITA=$3
SORGENTI=$(cd "$(dirname "$0")/../.." && pwd)
VERSIONE=${4:-$(git -C "$SORGENTI" log -1 --format=%cd --date=format:%Y.%m.%d)}

case $ARCH in amd64|arm64) ;; *) echo "architettura non valida: $ARCH" >&2; exit 1 ;; esac
for f in "$ESEGUIBILE" "$SORGENTI/locatori.db.lzma" "$SORGENTI/nominativi.db.lzma"; do
    [ -f "$f" ] || { echo "manca $f" >&2; exit 1; }
done

LAVORO=$(mktemp -d)
trap 'rm -rf "$LAVORO"' EXIT
R=$LAVORO/rflog
mkdir -p "$R/DEBIAN" "$R/usr/bin" "$R/usr/lib/rflog" "$R/usr/share/rflog" "$R/usr/share/applications" \
         "$R/usr/share/icons/hicolor/256x256/apps" "$R/usr/share/doc/rflog"

install -m 755 "$ESEGUIBILE" "$R/usr/lib/rflog/RFLog"
# senza simboli di debug: il pacchetto pesa meno (strip dell'architettura giusta, se c'è)
STRIP=strip
[ "$ARCH" = amd64 ] && [ "$(dpkg --print-architecture)" != amd64 ] && STRIP=$(command -v llvm-strip || echo true)
"$STRIP" --strip-unneeded "$R/usr/lib/rflog/RFLog" 2>/dev/null || true

install -m 644 "$SORGENTI/locatori.db.lzma" "$SORGENTI/nominativi.db.lzma" "$R/usr/share/rflog/"
echo "$VERSIONE" > "$R/usr/share/rflog/versione"
install -m 644 "$SORGENTI/antenna_log_trasparente.png" "$R/usr/share/icons/hicolor/256x256/apps/rflog.png"

cat > "$R/usr/bin/rflog" <<'FINE'
#!/bin/sh
# Avvio di RFLog: i database e il log stanno in ~/.local/share/rflog.
set -e
PREFISSO=${RFLOG_PREFISSO:-/usr}
DATI=${XDG_DATA_HOME:-$HOME/.local/share}/rflog
mkdir -p "$DATI"
cd "$DATI"
VERSIONE=$(cat "$PREFISSO/share/rflog/versione")

# locatori.db solo la prima volta: RFLog ci salva colori e modifiche
if [ ! -f locatori.db ]; then
    echo "RFLog: preparo locatori.db (solo al primo avvio)..." >&2
    xz --format=lzma -dc "$PREFISSO/share/rflog/locatori.db.lzma" > .locatori.db.tmp
    mv .locatori.db.tmp locatori.db
fi
# nominativi.db si aggiorna a ogni versione del pacchetto (RFLog lo legge e basta)
if [ ! -f nominativi.db ] || [ "$(cat .versione-nominativi 2>/dev/null)" != "$VERSIONE" ]; then
    xz --format=lzma -dc "$PREFISSO/share/rflog/nominativi.db.lzma" > .nominativi.db.tmp
    rm -f nominativi.db-wal nominativi.db-shm
    mv .nominativi.db.tmp nominativi.db
    echo "$VERSIONE" > .versione-nominativi
fi
exec "$PREFISSO/lib/rflog/RFLog" "$@"
FINE
chmod 755 "$R/usr/bin/rflog"

cat > "$R/usr/share/applications/rflog.desktop" <<'FINE'
[Desktop Entry]
Type=Application
Name=RFLog
GenericName=Ham radio logbook
GenericName[it]=Log radioamatoriale
GenericName[de]=Amateurfunk-Logbuch
Comment=Amateur radio log with locator maps
Comment[it]=Log dei collegamenti radioamatoriali con le mappe dei locatori
Comment[de]=Amateurfunk-Log mit Locator-Karten
Exec=rflog
Icon=rflog
Terminal=false
Categories=HamRadio;Network;Qt;
Keywords=ham;radio;log;qso;locator;maidenhead;adif;edi;
FINE

{
    echo "Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/"
    echo "Upstream-Name: RFLog"
    echo "Source: https://github.com/DoppiaZeta/RFLog"
    echo
    echo "Files: *"
    echo "License: BSD-3-Clause"
    echo
    sed 's/^$/./; s/^/ /' "$SORGENTI/LICENSE.txt"
    echo
    echo "Files: usr/share/rflog/locatori.db.lzma"
    echo "License: CC-BY-SA-4.0 and CC-BY-4.0"
    echo
    sed 's/^$/./; s/^/ /' "$SORGENTI/LICENSE_locatoriDB.txt"
} > "$R/usr/share/doc/rflog/copyright"

DIMENSIONE=$(du -sk "$R/usr" | cut -f1)
cat > "$R/DEBIAN/control" <<FINE
Package: rflog
Version: $VERSIONE
Architecture: $ARCH
Maintainer: Tommaso Moro (IN3KGW)
Installed-Size: $DIMENSIONE
Depends: libc6 (>= 2.38), libgcc-s1 (>= 3.3.1), libstdc++6 (>= 11), libqt6core6t64 (>= 6.8.2), libqt6gui6 (>= 6.8.2), libqt6widgets6 (>= 6.1.2), libqt6sql6 (>= 6.1.2), libqt6sql6-sqlite, libqt6concurrent6 (>= 6.1.2), qt6-qpa-plugins, xz-utils
Section: hamradio
Priority: optional
Homepage: https://www.in3kgw.it/rflog.html
Description: amateur radio logbook with offline locator maps
 RFLog keeps the log of amateur radio contacts and shows every QSO on a map:
 geographic (terrain and snow), political, by country, region, province and
 municipality. It works without Internet: callsigns, locators and maps are in
 local databases. Imports ADIF and EDI logs, exports ADIF, computes distance,
 bearing, CQ and ITU zones.
FINE

mkdir -p "$USCITA"
dpkg-deb --root-owner-group -Zxz --build "$R" "$USCITA/rflog_${VERSIONE}_${ARCH}.deb"
