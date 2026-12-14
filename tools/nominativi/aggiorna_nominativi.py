#!/usr/bin/env python3
"""Aggiorna nominativi.db (nominativo -> locatore) da fonti pubbliche e da log.

Fonti:
  - WSPR, tramite wspr.live: copia pubblica di tutti gli spot di WSPRnet,
    interrogabile in SQL. Ogni spot ha il nominativo e il locatore sia di chi
    trasmette sia di chi riceve, scritti dalle stazioni stesse. Una query al
    giorno (pochi secondi) basta: si chiede solo il riassunto per nominativo.
  - File .tsv (nominativo, locatore, AAAAMMGG): i log caricati sul sito e approvati.
  - Log ADIF (.adi, .adif) ed EDI (.edi): i propri QSO o quelli che altri
    caricano sul server. Si prendono CALL + GRIDSQUARE (ADIF) e il nominativo
    con il locatore ricevuto (EDI), più la stazione stessa (STATION_CALLSIGN +
    MY_GRIDSQUARE, PCall + PWWLo).

Regole:
  - Locatore valido a 6 caratteri (AA00AA..RR99XX), escluso JJ00AA (0°, 0°:
    il valore di default di molti programmi).
  - Nominativo plausibile, senza "/" (portatili e mobili cambiano posto).
    Si scartano i nominativi che iniziano con 0 o Q, usati dai palloni sonda
    per la telemetria WSPR: il loro locatore cambia di continuo.
  - WSPR: per ogni nominativo si tiene il locatore più frequente, solo se ha
    almeno 3 spot e almeno il 70% degli spot di quel nominativo.
  - Gli spot si scaricano a blocchi di 30 giorni (una query per blocco).
  - Vince il dato più recente: un locatore già nel database viene cambiato
    solo se la nuova data è uguale o successiva. Le date impossibili (nel
    futuro) del database contano come vecchie.

Uso:
  aggiorna_nominativi.py nominativi.db [--giorni 30] [--log CARTELLA_O_FILE ...]
                         [--senza-wspr] [--lzma] [--prova]

  --prova   mostra cosa cambierebbe senza scrivere
  --lzma    scrive anche nominativi.db.lzma accanto al database (stesso formato
            del repository, si apre con "unxz -k")

Il database viene scritto su una copia e poi sostituito in un colpo solo, così
chi lo scarica nel frattempo non trova mai un file a metà.

Esempio di cron (ogni notte alle 3:15):
  15 3 * * * /usr/bin/python3 /percorso/aggiorna_nominativi.py /srv/rflog/nominativi.db \\
      --log /srv/rflog/log --lzma >> /var/log/aggiorna_nominativi.log 2>&1
"""

import argparse
import collections
import datetime
import lzma
import os
import pathlib
import re
import shutil
import sqlite3
import sys
import tempfile
import time
import urllib.parse
import urllib.request

WSPR_LIVE = 'https://db1.wspr.live/'
USER_AGENT = 'RFLog-aggiorna-nominativi/1.0'

LOCATORE = re.compile(r'^[A-R]{2}[0-9]{2}[A-X]{2}$')
# Prefisso (1-3 caratteri), cifra, suffisso di 1-4 lettere: IZ1ABC, 9A1AA, 3DA0RU, VP2EAA.
NOMINATIVO = re.compile(r'^[A-Z0-9]{1,3}[0-9][A-Z0-9]{0,3}[A-Z]$')
LOCATORI_FINTI = {'JJ00AA', 'AA00AA'}

WSPR_MIN_SPOT = 3
WSPR_MIN_QUOTA = 0.7
BLOCCO_GIORNI = 30


def oggi():
    return int(datetime.datetime.now(datetime.timezone.utc).strftime('%Y%m%d'))


def locatore_valido(loc):
    loc = (loc or '').strip().upper()
    return loc if LOCATORE.match(loc) and loc not in LOCATORI_FINTI else None


def nominativo_valido(call):
    call = (call or '').strip().upper()
    if not NOMINATIVO.match(call) or call[0] in '0Q':
        return None
    if not any(c.isalpha() for c in call[:2]):
        return None  # due cifre in testa: non è un prefisso
    return call


class Raccolta:
    """nominativo -> (locatore, data AAAAMMGG, fonte), tenendo il più recente."""

    def __init__(self):
        self.dati = {}
        self.per_fonte = collections.Counter()

    def aggiungi(self, call, loc, data, fonte):
        call, loc = nominativo_valido(call), locatore_valido(loc)
        if not call or not loc or not (20000101 <= data <= oggi()):
            return
        attuale = self.dati.get(call)
        if attuale is None or data >= attuale[1]:
            self.dati[call] = (loc, data, fonte)
        self.per_fonte[fonte] += 1


# --- WSPR ---------------------------------------------------------------

def query_wspr(da, a):
    """Riassunto (nominativo, locatore, spot, ultima data) degli spot fra da e a giorni fa."""
    finestra = f'time > now() - INTERVAL {int(da)} DAY AND time <= now() - INTERVAL {int(a)} DAY'
    query = f"""
        SELECT sign, loc, count() AS n, toYYYYMMDD(max(t)) AS ultimo FROM (
            SELECT upper(tx_sign) AS sign, upper(tx_loc) AS loc, time AS t FROM wspr.rx
                WHERE {finestra} AND length(tx_loc) = 6
            UNION ALL
            SELECT upper(rx_sign), upper(rx_loc), time FROM wspr.rx
                WHERE {finestra} AND length(rx_loc) = 6
        ) GROUP BY sign, loc FORMAT TSV"""
    url = WSPR_LIVE + '?' + urllib.parse.urlencode({'query': query})
    richiesta = urllib.request.Request(url, headers={'User-Agent': USER_AGENT})
    for tentativo in range(3):
        try:
            with urllib.request.urlopen(richiesta, timeout=600) as risposta:
                return risposta.read().decode('utf-8', 'replace').splitlines()
        except OSError:
            if tentativo == 2:
                raise
            time.sleep(30)


def scarica_wspr(raccolta, giorni):
    # Una query per ogni blocco di 30 giorni: un anno intero in una volta va in timeout.
    conteggi = collections.defaultdict(lambda: [0, 0])  # (nominativo, locatore) -> [spot, ultima data]
    for a in range(0, giorni, BLOCCO_GIORNI):
        da = min(giorni, a + BLOCCO_GIORNI)
        for riga in query_wspr(da, a):
            c = riga.split('\t')
            if len(c) == 4 and c[2].isdigit() and c[3].isdigit():
                v = conteggi[(c[0], c[1])]
                v[0] += int(c[2])
                v[1] = max(v[1], int(c[3]))
        if da < giorni:
            time.sleep(2)  # gentilezza verso il server

    per_nominativo = collections.defaultdict(list)
    for (call, loc), (n, data) in conteggi.items():
        per_nominativo[call].append((n, loc, data))

    scartati = 0
    for call, locatori in per_nominativo.items():
        totale = sum(n for n, _, _ in locatori)
        n, loc, data = max(locatori)
        if n >= WSPR_MIN_SPOT and n >= WSPR_MIN_QUOTA * totale:
            raccolta.aggiungi(call, loc, data, 'wspr')
        else:
            scartati += 1
    print(f'wspr.live: {len(per_nominativo)} nominativi negli ultimi {giorni} giorni, '
          f'{scartati} scartati (pochi spot o locatore che cambia)')


# --- ADIF ---------------------------------------------------------------

# Un campo <NOME:lunghezza> o <NOME:lunghezza:tipo>, oppure la fine di un record.
ETICHETTA_ADIF = re.compile(r'<([A-Za-z_]+)(?::(\d+)(?::[A-Za-z])?)?>')


def leggi_adif(raccolta, percorso):
    testo = percorso.read_text(encoding='utf-8', errors='replace')
    inizio = re.search(r'<eoh>', testo, re.I)
    pos = inizio.end() if inizio else 0
    record = {}
    while (m := ETICHETTA_ADIF.search(testo, pos)):
        nome = m.group(1).upper()
        if m.group(2) is None:
            if nome == 'EOR':
                registra_adif(raccolta, record)
                record = {}
            pos = m.end()
            continue
        lunghezza = int(m.group(2))
        record[nome] = testo[m.end():m.end() + lunghezza]
        pos = m.end() + lunghezza


def registra_adif(raccolta, r):
    data = int(r['QSO_DATE']) if r.get('QSO_DATE', '').isdigit() else 0
    raccolta.aggiungi(r.get('CALL'), r.get('GRIDSQUARE', '')[:6], data, 'log')
    raccolta.aggiungi(r.get('STATION_CALLSIGN') or r.get('OPERATOR'), r.get('MY_GRIDSQUARE', '')[:6], data, 'log')


# --- EDI ----------------------------------------------------------------

def leggi_edi(raccolta, percorso):
    intestazione = {}
    sezione = ''
    ultima_data = 0
    for riga in percorso.read_text(encoding='utf-8', errors='replace').splitlines():
        riga = riga.strip()
        if riga.startswith('[') and riga.endswith(']'):
            sezione = riga[1:-1].upper()
            continue
        if sezione.startswith('REG1TEST') and '=' in riga:
            k, v = riga.split('=', 1)
            intestazione[k.strip().upper()] = v.strip()
        elif sezione.startswith('QSORECORDS'):
            c = riga.split(';')
            if len(c) > 9 and len(c[0]) == 6 and c[0].isdigit():
                data = 20000000 + int(c[0])  # AAMMGG
                ultima_data = max(ultima_data, data)
                raccolta.aggiungi(c[2], c[9], data, 'log')
    raccolta.aggiungi(intestazione.get('PCALL'), intestazione.get('PWWLO'), ultima_data, 'log')


def leggi_tsv(raccolta, percorso):
    """nominativo, locatore, data AAAAMMGG separati da tabulazione: i caricamenti approvati sul sito."""
    for riga in percorso.read_text(encoding='utf-8', errors='replace').splitlines():
        c = riga.split('\t')
        if len(c) >= 3 and c[2].strip().isdigit():
            raccolta.aggiungi(c[0], c[1], int(c[2]), 'log')


def leggi_log(raccolta, percorsi):
    file = []
    for p in map(pathlib.Path, percorsi):
        file += sorted(x for x in p.rglob('*') if x.is_file()) if p.is_dir() else [p]
    letti = 0
    for f in file:
        estensione = f.suffix.lower()
        try:
            if estensione in ('.adi', '.adif'):
                leggi_adif(raccolta, f)
            elif estensione == '.edi':
                leggi_edi(raccolta, f)
            elif estensione == '.tsv':
                leggi_tsv(raccolta, f)
            else:
                continue
            letti += 1
        except (OSError, ValueError) as e:
            print(f'  {f}: {e}', file=sys.stderr)
    print(f'log: {letti} file letti')


# --- Database -----------------------------------------------------------

def aggiorna_db(percorso, raccolta, prova):
    limite = oggi()
    db = sqlite3.connect(f'file:{percorso}?mode=ro', uri=True)
    esistenti = {c: (l, d if d and d <= limite else 0)
                 for c, l, d in db.execute('SELECT nominativo, locatore, lastupdate FROM nominativi')}
    db.close()

    nuovi, cambiati, confermati = [], [], []
    for call, (loc, data, _) in raccolta.dati.items():
        if call not in esistenti:
            nuovi.append((call, loc, data))
        else:
            vecchio_loc, vecchia_data = esistenti[call]
            if data < vecchia_data:
                continue
            if loc != vecchio_loc:
                cambiati.append((call, vecchio_loc, loc, data))
            elif data > vecchia_data:
                confermati.append((call, loc, data))

    print(f'nuovi: {len(nuovi)}, locatore cambiato: {len(cambiati)}, '
          f'confermati con data più recente: {len(confermati)} (su {len(esistenti)} nel database)')
    for call, vecchio, loc, data in sorted(cambiati)[:15]:
        print(f'  {call}: {vecchio or "-"} -> {loc} ({data})')
    if prova or not (nuovi or cambiati or confermati):
        return False

    cartella = os.path.dirname(os.path.abspath(percorso))
    fd, temporaneo = tempfile.mkstemp(prefix='.nominativi-', suffix='.db', dir=cartella)
    os.close(fd)
    try:
        # Backup di SQLite e non copia del file: include anche quello che è ancora nel -wal.
        sorgente = sqlite3.connect(f'file:{percorso}?mode=ro', uri=True)
        db = sqlite3.connect(temporaneo)
        sorgente.backup(db)
        sorgente.close()
        db.execute('PRAGMA journal_mode = DELETE')
        with db:
            db.executemany('INSERT OR REPLACE INTO nominativi (nominativo, locatore, lastupdate) VALUES (?, ?, ?)',
                           nuovi + [(c, l, d) for c, _, l, d in cambiati] + confermati)
        controllo = db.execute('PRAGMA integrity_check').fetchone()[0]
        db.execute('VACUUM')
        db.close()
        if controllo != 'ok':
            raise RuntimeError(f'controllo di integrità fallito: {controllo}')
        os.chmod(temporaneo, os.stat(percorso).st_mode & 0o777)
        os.replace(temporaneo, percorso)
    finally:
        if os.path.exists(temporaneo):
            os.remove(temporaneo)
    print(f'scritto {percorso}')
    return True


def scrivi_lzma(percorso):
    destinazione = percorso + '.lzma'
    temporaneo = destinazione + '.tmp'
    with open(percorso, 'rb') as sorgente, lzma.open(temporaneo, 'wb', format=lzma.FORMAT_ALONE, preset=9) as dest:
        shutil.copyfileobj(sorgente, dest, 1 << 20)
    os.replace(temporaneo, destinazione)
    print(f'scritto {destinazione} ({os.path.getsize(destinazione) / 1e6:.1f} MB)')


def main():
    a = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    a.add_argument('db', help='nominativi.db da aggiornare')
    a.add_argument('--giorni', type=int, default=30, help='giorni di spot WSPR da leggere (default 30)')
    a.add_argument('--log', nargs='*', default=[], help='file o cartelle di log ADIF/EDI')
    a.add_argument('--senza-wspr', action='store_true', help='non interrogare wspr.live')
    a.add_argument('--lzma', action='store_true', help='scrivi anche il .lzma compresso')
    a.add_argument('--prova', action='store_true', help='non scrivere niente')
    a = a.parse_args()

    if not os.path.isfile(a.db):
        sys.exit(f'{a.db}: non trovato')
    raccolta = Raccolta()
    if not a.senza_wspr:
        try:
            scarica_wspr(raccolta, a.giorni)
        except OSError as e:
            print(f'wspr.live non raggiungibile: {e}', file=sys.stderr)
    if a.log:
        leggi_log(raccolta, a.log)
    print(f'nominativi validi raccolti: {len(raccolta.dati)}')

    if aggiorna_db(a.db, raccolta, a.prova) and a.lzma:
        scrivi_lzma(a.db)


if __name__ == '__main__':
    main()
