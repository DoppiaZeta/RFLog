#!/bin/sh
# Crea l'AppImage di RFLog: un solo file che contiene il programma, Qt e i database
# e funziona sulla maggior parte delle distribuzioni Linux (Ubuntu, Mint, Fedora, Arch...).
#
#   tools/pacchetto/crea_appimage.sh <eseguibile RFLog> <cartella di uscita> <versione>
#
# Serve linuxdeploy con il plugin qt (nel PATH come linuxdeploy e linuxdeploy-plugin-qt),
# e qmake nel PATH: è il Qt che finisce dentro l'AppImage. Compilare su una distribuzione
# vecchia (Ubuntu 22.04): l'AppImage gira sulle distribuzioni con glibc uguale o più recente.
#
# All'avvio usa lo stesso script del pacchetto .deb (rflog.sh): database e log in
# ~/.local/share/rflog, copiati la prima volta dall'AppImage.
# Le licenze (Qt e librerie incluse) sono in usr/share/rflog/LICENZE dentro l'AppImage
# (./RFLog-x86_64.AppImage --appimage-extract per vederle).
set -eu

ESEGUIBILE=$1
USCITA=$2
VERSIONE=$3
SORGENTI=$(cd "$(dirname "$0")/../.." && pwd)
ARCH=$(uname -m)

LAVORO=$(mktemp -d)
trap 'rm -rf "$LAVORO"' EXIT
A=$LAVORO/AppDir
mkdir -p "$A/usr/bin" "$A/usr/share/rflog"

xz --format=lzma -dc "$SORGENTI/locatori.db.lzma" > "$A/usr/share/rflog/locatori.db"
xz --format=lzma -dc "$SORGENTI/nominativi.db.lzma" > "$A/usr/share/rflog/nominativi.db"
echo "$VERSIONE" > "$A/usr/share/rflog/versione"
install -m 755 "$SORGENTI/tools/pacchetto/rflog.sh" "$A/usr/bin/rflog"

cat > "$LAVORO/AppRun" <<'FINE'
#!/bin/sh
APPDIR=${APPDIR:-$(dirname "$(readlink -f "$0")")}
export RFLOG_PREFISSO="$APPDIR/usr" RFLOG_PROGRAMMA="$APPDIR/usr/bin/RFLog"
exec "$APPDIR/usr/bin/rflog" "$@"
FINE
chmod 755 "$LAVORO/AppRun"

cat > "$LAVORO/rflog.desktop" <<'FINE'
[Desktop Entry]
Type=Application
Name=RFLog
GenericName=Ham radio logbook
Comment=Amateur radio log with locator maps
Exec=RFLog
Icon=rflog
Terminal=false
Categories=HamRadio;Network;Qt;
FINE
cp "$SORGENTI/antenna_log_trasparente.png" "$LAVORO/rflog.png"

# solo il driver SQLite: gli altri (PostgreSQL, MySQL, ODBC...) vorrebbero librerie che non ci sono
PLUGIN=$(qmake -query QT_INSTALL_PLUGINS)
for f in "$PLUGIN"/sqldrivers/*; do
    case $(basename "$f") in libqsqlite.so) ;; *) rm -f "$f" ;; esac
done

export LDAI_OUTPUT="$USCITA/RFLog-$ARCH.AppImage" VERSION="$VERSIONE" QMAKE=qmake
mkdir -p "$USCITA"
# 1) cartella del programma con Qt e le librerie che servono
linuxdeploy --appdir "$A" -e "$ESEGUIBILE" -d "$LAVORO/rflog.desktop" -i "$LAVORO/rflog.png" \
    --custom-apprun "$LAVORO/AppRun" --plugin qt

# 2) licenze: Qt (LGPL v3, sorgente, codice di terzi) e le librerie di sistema incluse, con il loro copyright
QTLIB=$(qmake -query QT_INSTALL_LIBS)
: > "$LAVORO/sistema.tsv"
for f in "$A"/usr/lib/*.so*; do
    n=$(basename "$f")
    case $n in libQt6*) continue ;; esac
    [ -e "$QTLIB/$n" ] && continue                   # viene dalla distribuzione di Qt (es. ICU): coperto da Qt/
    pkg=$(dpkg -S "*/$n" 2>/dev/null | head -1 | cut -d: -f1)
    [ -n "$pkg" ] || { echo "licenze: $n senza pacchetto" >&2; continue; }
    info=$(dpkg-query -W -f='${Version}\t${source:Package}\t${source:Version}' "$pkg")
    printf '%s\t%s\t%s\t/usr/share/doc/%s/copyright\n' "$n" "$pkg" "$info" "$pkg" >> "$LAVORO/sistema.tsv"
done
ICU=$(ls "$A"/usr/lib/libicuuc.so.* 2>/dev/null | head -1 | sed 's/.*\.so\.//')
python3 "$SORGENTI/tools/pacchetto/licenze.py" --qt "$(qmake -query QT_VERSION)" \
    --uscita "$A/usr/share/rflog/LICENZE" --sistema "$LAVORO/sistema.tsv" ${ICU:+--icu "$ICU"}
cat "$A/usr/share/rflog/LICENZE/LEGGIMI.txt"

# 3) il file AppImage
linuxdeploy --appdir "$A" --output appimage
ls -la "$USCITA"
