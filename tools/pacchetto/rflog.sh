#!/bin/sh
# Avvio di RFLog per Linux (pacchetto .deb e AppImage): i database e il log stanno in
# ~/.local/share/rflog. RFLog li apre dalla cartella corrente e scrive anche in locatori.db.
#   RFLOG_PREFISSO   dove sono share/rflog e il programma (default /usr; nell'AppImage $APPDIR/usr)
#   RFLOG_PROGRAMMA  il programma (default $RFLOG_PREFISSO/lib/rflog/RFLog)
set -e
PREFISSO=${RFLOG_PREFISSO:-/usr}
PROGRAMMA=${RFLOG_PROGRAMMA:-$PREFISSO/lib/rflog/RFLog}
SORGENTE=$PREFISSO/share/rflog
DATI=${XDG_DATA_HOME:-$HOME/.local/share}/rflog
mkdir -p "$DATI"
cd "$DATI"
VERSIONE=$(cat "$SORGENTE/versione")

# copia un database: già pronto (AppImage) o compresso in .lzma (pacchetto .deb)
estrai() {
    if [ -f "$SORGENTE/$1" ]; then
        cp "$SORGENTE/$1" ".$1.tmp"
    else
        xz --format=lzma -dc "$SORGENTE/$1.lzma" > ".$1.tmp"
    fi
    chmod 644 ".$1.tmp"
    rm -f "$1-wal" "$1-shm"
    mv ".$1.tmp" "$1"
}

# locatori.db solo la prima volta: RFLog ci salva colori e modifiche
if [ ! -f locatori.db ]; then
    echo "RFLog: preparo locatori.db (solo al primo avvio)..." >&2
    estrai locatori.db
fi
# nominativi.db si aggiorna a ogni nuova versione (RFLog lo legge e basta)
if [ ! -f nominativi.db ] || [ "$(cat .versione-nominativi 2>/dev/null)" != "$VERSIONE" ]; then
    estrai nominativi.db
    echo "$VERSIONE" > .versione-nominativi
fi
exec "$PROGRAMMA" "$@"
