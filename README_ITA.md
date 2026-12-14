# RFLog

RFLog è un’applicazione desktop basata su Qt per la gestione dei log radioamatoriali, con particolare attenzione alla **visualizzazione geografica offline**.

Il software è progettato per funzionare completamente senza connessione a Internet, risultando adatto a utilizzi portabili, postazioni remote e attività sul campo. Tutti i dati — inclusi nominativi, locator e mappe — sono gestiti localmente.

RFLog nasce con l’obiettivo di unire la gestione dei QSO all’analisi geografica, in un’applicazione desktop leggera e autonoma, senza dipendenze da servizi online.

**Sito:** https://www.in3kgw.it/rflog.html (schermate, database aggiornati ogni giorno, caricamento dei nominativi)

## Scarica

Pacchetti pronti, compilati automaticamente da GitHub Actions a ogni modifica ([release](https://github.com/DoppiaZeta/RFLog/releases/tag/ultima)):

- [RFLog-x86_64.AppImage](https://github.com/DoppiaZeta/RFLog/releases/download/ultima/RFLog-x86_64.AppImage): qualsiasi Linux recente su PC (Ubuntu 22.04+, Mint, Fedora, Arch...): `chmod +x RFLog-x86_64.AppImage` e avvialo; [aarch64](https://github.com/DoppiaZeta/RFLog/releases/download/ultima/RFLog-aarch64.AppImage) per ARM 64 bit (Ubuntu 24.04+)
- [rflog_amd64.deb](https://github.com/DoppiaZeta/RFLog/releases/download/ultima/rflog_amd64.deb): Debian 13 e derivate, PC x86-64
- [rflog_arm64.deb](https://github.com/DoppiaZeta/RFLog/releases/download/ultima/rflog_arm64.deb): Debian 13 e derivate su ARM 64 bit (Raspberry Pi OS trixie)
- [RFLog-windows-x64.zip](https://github.com/DoppiaZeta/RFLog/releases/download/ultima/RFLog-windows-x64.zip): Windows 10/11 64 bit, scompatta e avvia `RFLog.exe`
- [RFLog-macos.dmg](https://github.com/DoppiaZeta/RFLog/releases/download/ultima/RFLog-macos.dmg): macOS 13 o successivo (Mac Apple Silicon e Intel); non è firmato da Apple, quindi la prima volta tasto destro su RFLog e Apri

Su Linux: `sudo apt install ./rflog_amd64.deb`, poi avvia `rflog`.


## Requisiti (Debian/Ubuntu)

Installa i pacchetti necessari:

```bash
sudo apt-get update
sudo apt-get install -y \
  build-essential \
  qt6-base-dev \
  qt6-base-dev-tools \
  libqt6sql6-sqlite \
  xz-utils
```

> `xz-utils` serve per decomprimere i database `.lzma`.

## Compilazione

Da questa cartella:

```bash
qmake6 RFLog.pro
make -j"$(nproc)"
```

L’eseguibile `RFLog` verrà generato nella directory corrente.

## Database richiesti

Prima di avviare l’applicazione assicurati che i database siano presenti **nella stessa cartella dell’eseguibile**:

1. **nominativi.db.lzma**
   - Decomprimi il file nella stessa cartella dell’eseguibile.
   - Esempio:
     ```bash
     unxz -k nominativi.db.lzma
     ```

2. **locatori.db.lzma**
   - Decomprimi il file nella stessa cartella dell’eseguibile.
   - Esempio:
     ```bash
     unxz -k locatori.db.lzma
     ```
   - Se nella cartella c’è ancora il vecchio `locatori_fine.db` e manca `locatori.db`,
     RFLog lo converte da solo al primo avvio (circa un minuto) e scrive il rapporto
     in `conversione_locatori.log`. La conversione si può fare anche a mano con
     `tools/convertidb` (`convertidb locatori_fine.db locatori.db`).
   - Il `locatori.db` distribuito ha i nomi in inglese dove esistono (Lombardy, Milan,
     Bavaria...), presi da GeoNames con `tools/nomiinglesi/nomi_inglesi.py`; la
     conversione automatica dal vecchio file non li applica.

## Avvio

```bash
./RFLog
```
