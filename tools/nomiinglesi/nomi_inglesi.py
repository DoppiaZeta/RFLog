#!/usr/bin/env python3
"""Nomi inglesi e confini coerenti per locatori.db.

I nomi di GADM sono quasi sempre nella lingua locale, a volte in inglese
("Milano" accanto a "Florence"). Questo script usa i dati di GeoNames
(https://www.geonames.org, CC BY 4.0) per dare il nome inglese, quando esiste,
a regioni, province e comuni. L'abbinamento è per posizione: ogni città di
GeoNames cade in una cella del reticolo, quindi in una regione, provincia e
comune del database. Poi si controlla che il nome GADM sia davvero uno dei nomi
(in qualsiasi lingua) di quel luogo di GeoNames.

  - Regioni: la divisione di primo livello di GeoNames (admin1) che corrisponde
    alla regione in entrambi i versi e che ha il nome GADM fra i suoi nomi.
  - Comuni: se il comune è proprio quella città, la città ha almeno 50.000
    abitanti (i paesi piccoli non hanno esonimi) e il nome GADM è marcato in una
    lingua del paese diversa dall'inglese (Milano "it", Köln "de"). Così
    Bangalore o Mergui, già inglesi, non diventano Bengaluru o Myeik.
  - Province: se la provincia ha il nome della sua città principale, lo stesso
    nome inglese (Firenze -> Florence).
  - Si usa solo un nome marcato come inglese ("en"): i luoghi senza nome
    inglese (la grande maggioranza dei comuni) tengono il nome locale.
  - Se il nome GADM è già uno dei nomi inglesi del luogo non si cambia
    (Derry, Patras, Saint Albans restano così).
  - Non si cambia un nome che è solo un allungamento o un accorciamento
    dell'altro ("Erbach" / "Erbach im Odenwald", "Aegean" / "South Aegean").
  - Dal nome inglese si tolgono le parole amministrative ("Province of",
    "Canton of", "Oblast", "Governorate", "Region", ...): GADM non le usa.
  - Non si toccano le città dei paesi in cui l'inglese è la prima lingua
    (India: Bangalore resta Bangalore) né i nomi contesi (Kosovo, Cipro Nord).
  - Gli stati sono già in inglese.
  - Se il nome cambia solo per accenti, maiuscole o punteggiatura si tiene
    quello di GADM.

Inoltre corregge le celle di confine in cui stato e regione vengono da due
poligoni diversi (una regione della Finlandia "sotto" la Norvegia): quelle
celle passano allo stato della loro regione.

Uso:
  nomi_inglesi.py <cartella GeoNames> <locatori.db> [--scrivi] [--rapporto file]

Nella cartella GeoNames servono cities1000.txt, admin1CodesASCII.txt,
countryInfo.txt e alternateNamesV2.txt (https://download.geonames.org/export/dump/). Senza --scrivi mostra solo
cosa cambierebbe.
"""
import argparse
import collections
import json
import os
import re
import sqlite3
import sys
import unicodedata

LATO = 4320


LETTERE = str.maketrans({'ß': 'ss', 'ł': 'l', 'Ł': 'L', 'ø': 'o', 'Ø': 'O', 'æ': 'ae', 'Æ': 'AE',
                         'đ': 'd', 'Đ': 'D', 'ı': 'i', 'œ': 'oe', 'Œ': 'OE', 'þ': 'th', 'ð': 'd'})

# Parole amministrative intorno al nome, che GADM non usa.
PREFISSI = re.compile(r'^(?:the )?(?:(?:free (?:and )?hanseatic )?city of|free state of|state of|canton of|province of|'
                      r'county of|republic of|region of|department of|district of|prefecture of|municipality of|'
                      r'autonomous (?:region|republic|community|province) of|governorate of|emirate of|gmina|powiat|'
                      r'comunidad de|comunidad|comunitat|provincia di|provincia de|province de)\s+', re.I)
SUFFISSI = re.compile(r'\s+(?:oblast|krai|kray|okrug|autonomous okrug|republic|governorate|municipality|region|'
                      r'province|prefecture|county|district|department|voivodeship|city|city district|'
                      r'autonomous region|autonomous community|special administrative region|special capital|special capital region|territory|state|'
                      r'canton|land|emirate|division)$', re.I)


def ripulisci(nome):
    """Toglie le parole amministrative e quel che segue una virgola ("Leibnitz, Styria")."""
    n = nome.split(',')[0].strip()
    for _ in range(2):
        n2 = SUFFISSI.sub('', PREFISSI.sub('', n)).strip()
        if n2 == n:
            break
        n = n2
    return n or nome


def normalizza(nome):
    s = unicodedata.normalize('NFKD', nome.translate(LETTERE))
    s = ''.join(ch for ch in s if not unicodedata.combining(ch)).lower()
    s = ''.join(ch if ch.isalnum() and unicodedata.category(ch) != 'Lm' else ' ' for ch in s)
    return ' '.join(s.split())


# Nomi contesi fra lingue di comunità diverse: non si sceglie una parte.
STATI_ESCLUSI = {'Northern Cyprus', 'Kosovo'}
# Nomi di GeoNames controllati a mano (elenco completo rivisto il 2026-12-14):
# sbagliati, al contrario (verso la lingua locale) o peggiori del nome GADM.
NOMI_SCARTATI = {
    'Port Montt', 'Luanda Norte', 'Buenos Aires F.D.', 'Ngwaketsi', 'Central River', 'Ngouni',
    'Tombouctou', 'Banghazi', 'Middle Govĭ', 'Mexico', 'FCT', 'Distrito Federal', 'Aḑ Ḑāli‘',
    'Hadramaout', 'Cuzco', 'Carlsbad', 'Basilicate', 'Jewish Autonomous', 'Ad Dakhiliyah', 'Valencia',
}

ABBREVIAZIONI = {'saint': 'st', 'sankt': 'st', 'sainte': 'ste', 'mount': 'mt', 'fort': 'ft'}
POPOLAZIONE_MINIMA = 50000


def parole(nome):
    return [ABBREVIAZIONI.get(p, p) for p in normalizza(nome).split()]


def chiave(nome):
    """Confronto più largo: solo lettere e cifre, senza spazi né punteggiatura."""
    return ''.join(parole(nome))


def solo_traslitterazione(vecchio, nuovo):
    """Ibbenbüren -> Ibbenbueren: stesso nome scritto senza dieresi."""
    n = chiave(nuovo).replace('ae', 'a').replace('oe', 'o').replace('ue', 'u')
    return n == chiave(vecchio).replace('ae', 'a').replace('oe', 'o').replace('ue', 'u')


def solo_varianti(vecchio, nuovo):
    """True se un nome contiene tutte le parole dell'altro (allungamento o accorciamento)."""
    a, b = set(parole(vecchio)), set(parole(nuovo))
    return a <= b or b <= a


def cella(lat, lon):
    lon_i = min(LATO - 1, max(0, int((lon + 180.0) * 12)))
    lat_i = min(LATO - 1, max(0, int((lat + 90.0) * 24)))
    return lon_i, lat_i


def leggi_citta(cartella):
    citta = []
    with open(f'{cartella}/cities1000.txt', encoding='utf-8') as f:
        for riga in f:
            c = riga.rstrip('\n').split('\t')
            citta.append({
                'id': int(c[0]), 'nome': c[1], 'ascii': c[2],
                'alternativi': [x for x in c[3].split(',') if x],
                'lat': float(c[4]), 'lon': float(c[5]),
                'paese': c[8], 'admin1': c[10],
                'popolazione': int(c[14] or 0),
            })
    return citta


def leggi_admin1(cartella):
    """codice (es. IT.09) -> (nome, geonameid)"""
    nomi = {}
    with open(f'{cartella}/admin1CodesASCII.txt', encoding='utf-8') as f:
        for riga in f:
            c = riga.rstrip('\n').split('\t')
            nomi[c[0]] = (c[1], int(c[3]))
    return nomi


def leggi_lingue(cartella):
    """paese -> lingue del paese diverse dall'inglese (it, de, ...)."""
    lingue = {}
    with open(f'{cartella}/countryInfo.txt', encoding='utf-8') as f:
        for riga in f:
            if riga.startswith('#'):
                continue
            c = riga.rstrip('\n').split('\t')
            if len(c) > 15:
                tutte = [x.split('-')[0] for x in c[15].split(',') if x]
            # Paesi con l'inglese come prima lingua: i nomi GADM sono già inglesi.
            lingue[c[0]] = set() if tutte[:1] == ['en'] else set(tutte) - {'en'}
    return lingue


def leggi_alternativi(cartella, ids):
    """Per ogni geonameid in ids: nome inglese (o None), chiavi di tutti i suoi nomi
    e chiavi dei suoi nomi inglesi."""
    candidati = collections.defaultdict(list)
    tutti = collections.defaultdict(set)
    inglesi = collections.defaultdict(set)
    locali = collections.defaultdict(lambda: collections.defaultdict(set))  # gid -> lingua -> chiavi
    preferiti = {}                          # nome inglese marcato come preferito
    tecnici = {'link', 'post', 'iata', 'icao', 'faac', 'tcid', 'unlc', 'abbr', 'wkdt', 'phon', 'piny'}
    with open(f'{cartella}/alternateNamesV2.txt', encoding='utf-8') as f:
        for riga in f:
            c = riga.rstrip('\n').split('\t')
            gid = int(c[1])
            if gid not in ids:
                continue
            lingua, nome = c[2], c[3]
            if lingua in tecnici:
                continue
            colloquiale = len(c) > 6 and c[6] == '1'
            storico = len(c) > 7 and c[7] == '1'
            if not storico:
                tutti[gid].add(chiave(nome))
            if lingua and lingua != 'en' and not storico:
                locali[gid][lingua].add(chiave(nome))
            if lingua == 'en' and not storico and not colloquiale and len(c) > 4 and c[4] == '1':
                preferiti[gid] = ripulisci(nome)
            if lingua == 'en' and not storico:
                inglesi[gid].add(chiave(nome))
                inglesi[gid].add(chiave(ripulisci(nome)))
            if lingua == 'en' and not colloquiale and not storico:
                preferito = len(c) > 4 and c[4] == '1'
                corto = len(c) > 5 and c[5] == '1'
                candidati[gid].append((not preferito, not corto, len(nome), nome))
    inglese = {gid: ripulisci(min(v)[3]) for gid, v in candidati.items()}
    return inglese, tutti, inglesi, locali, preferiti


def area_della_citta(db, lat, lon):
    """Area della cella della città; se è in mare (città sulla costa) la più vicina entro 2 celle."""
    lon_i, lat_i = cella(lat, lon)
    migliore = None
    for r in range(0, 3):
        for dl in range(-r, r + 1):
            for dt in range(-r, r + 1):
                if max(abs(dl), abs(dt)) != r:
                    continue
                x = (lon_i + dl) % LATO
                y = lat_i + dt
                if not 0 <= y < LATO:
                    continue
                riga = db.execute('SELECT area FROM locatori WHERE id = ?', (x * LATO + y,)).fetchone()
                if riga:
                    d = dl * dl + dt * dt
                    if migliore is None or d < migliore[0]:
                        migliore = (d, riga[0])
        if migliore:
            return migliore[1]
    return None


class Gruppi:
    def __init__(self, db):
        self.stati = {i: n for i, n in db.execute('SELECT id, nome FROM stati')}
        self.regioni = {i: (s, n) for i, s, n in db.execute('SELECT id, stato, nome FROM regioni')}
        self.province = {i: (s, r, n) for i, s, r, n in db.execute('SELECT id, stato, regione, nome FROM province')}
        self.comuni = {i: (s, r, p, n) for i, s, r, p, n in db.execute('SELECT id, stato, regione, provincia, nome FROM comuni')}
        self.aree = {i: (s, r, p, c) for i, s, r, p, c in db.execute('SELECT id, stato, regione, provincia, comune FROM aree')}


def abbina_regioni(gruppi, citta_aree, admin1, inglese, tutti, inglesi):
    """Regione GADM <-> admin1 GeoNames che si scelgono a vicenda (pesi = popolazione)."""
    voti = collections.defaultdict(collections.Counter)    # regione -> admin1 -> peso
    inversi = collections.defaultdict(collections.Counter)  # admin1 -> regione -> peso
    for c, area in citta_aree:
        regione = gruppi.aree[area][1]
        if not regione or not c['admin1']:
            continue
        codice = f"{c['paese']}.{c['admin1']}"
        if codice not in admin1:
            continue
        peso = c['popolazione'] + 1000
        voti[regione][codice] += peso
        inversi[codice][regione] += peso

    nuovi = {}
    for regione, conteggio in voti.items():
        codice, peso = conteggio.most_common(1)[0]
        if peso < 0.6 * sum(conteggio.values()):
            continue
        reg_inversa, peso_inv = inversi[codice].most_common(1)[0]
        if reg_inversa != regione or peso_inv < 0.6 * sum(inversi[codice].values()):
            continue
        if sum(1 for _ in conteggio) and peso < 3000:  # almeno qualche città
            continue
        vecchio = gruppi.regioni[regione][1]
        nome_geo, gid = admin1[codice]
        nuovo = inglese.get(gid)
        if not nuovo:
            continue
        # Il nome GADM deve essere un nome di quella divisione (anche "Amur" per "Amur Oblast").
        k = chiave(vecchio)
        nomi = tutti.get(gid, set()) | {chiave(nome_geo)}
        if k not in nomi and not (len(k) >= 4 and any(n.startswith(k) for n in nomi)):
            continue
        if k in inglesi.get(gid, set()):
            continue  # è già un nome inglese
        if chiave(nuovo) != k and not solo_varianti(vecchio, nuovo):
            nuovi[regione] = nuovo
    return nuovi


def abbina_comuni_province(gruppi, citta_aree, inglese, tutti, inglesi, locali, lingue):
    """Comuni (e province con lo stesso nome) che sono proprio una città con nome inglese diverso."""
    comuni = {}
    peso_comune = {}
    for c, area in citta_aree:
        _, regione, provincia, comune = gruppi.aree[area]
        if not comune or c['popolazione'] < POPOLAZIONE_MINIMA:
            continue
        vecchio = gruppi.comuni[comune][3]
        nuovo = inglese.get(c['id'])
        if not nuovo:
            continue
        k = chiave(vecchio)
        nomi_locali = locali.get(c['id'], {})
        if not any(k in nomi_locali.get(l, ()) for l in lingue.get(c['paese'], ())):
            continue  # il nome GADM non è un nome nella lingua del paese
        nomi_citta = tutti.get(c['id'], set()) | {chiave(c['nome']), chiave(c['ascii'])}
        if k not in nomi_citta:
            continue  # il comune non è questa città
        # Più città nello stesso comune: vince la più popolosa.
        if c['popolazione'] > peso_comune.get(comune, -1):
            peso_comune[comune] = c['popolazione']
            if chiave(nuovo) != k and k not in inglesi.get(c['id'], set()) and not solo_varianti(vecchio, nuovo):
                comuni[comune] = nuovo
            else:
                comuni.pop(comune, None)

    province = {}
    for comune, nuovo in comuni.items():
        s, r, p, vecchio = gruppi.comuni[comune]
        if p and chiave(gruppi.province[p][2]) == chiave(vecchio):
            province[p] = nuovo
    return comuni, province


def correggi_confini(db, gruppi, log):
    """Celle di confine con la regione di uno stato e lo stato di un altro: passano allo
    stato della loro regione (Lapland "sotto" la Norvegia torna alla Finlandia)."""
    celle = dict(db.execute('SELECT a.regione, COUNT(*) FROM locatori l JOIN aree a ON a.id = l.area '
                            'WHERE a.regione IS NOT NULL GROUP BY a.regione'))
    bbox = {i: (a, b, c, d) for i, a, b, c, d in db.execute('SELECT id, lon_min, lon_max, lat_min, lat_max FROM regioni')}
    per_nome = collections.defaultdict(list)
    for rid, (stato, nome) in gruppi.regioni.items():
        per_nome[nome].append(rid)

    spostamenti = {}  # regione sbagliata -> regione giusta
    for nome, ids in per_nome.items():
        for r in ids:
            n = celle.get(r, 0)
            if n == 0 or n >= 50:
                continue
            for o in ids:
                if o == r or gruppi.regioni[o][0] == gruppi.regioni[r][0]:
                    continue
                a, b = bbox[r], bbox[o]
                vicine = a[0] <= b[1] + 2 and b[0] <= a[1] + 2 and a[2] <= b[3] + 2 and b[2] <= a[3] + 2
                m = celle.get(o, 0)
                # Pochissime celle rispetto alla regione omonima dello stato vicino: è un
                # pezzo di confine. Per regioni piccole (Thurgau 29 celle) basta il 30%.
                if vicine and (n < 0.02 * m or (n <= 10 and n < 0.3 * m)):
                    spostamenti[r] = o
                    break
    log(f'regioni di confine sotto lo stato sbagliato: {len(spostamenti)}, '
        f'celle: {sum(celle[r] for r in spostamenti)}')
    return spostamenti


def applica_confini(db, gruppi, spostamenti):
    """Riassegna le aree delle regioni sbagliate e toglie i gruppi rimasti vuoti."""
    def gruppo(tabella, colonne, valori, nome, colore):
        cond = ' AND '.join(f'{c} IS ?' for c in colonne)
        riga = db.execute(f'SELECT id FROM {tabella} WHERE {cond} AND nome = ?', (*valori, nome)).fetchone()
        if riga:
            return riga[0]
        cur = db.execute(f'INSERT INTO {tabella} ({", ".join(colonne)}, nome, colore) VALUES ({", ".join("?" * len(colonne))}, ?, ?)',
                         (*valori, nome, colore))
        return cur.lastrowid

    toccati = {'stati': set(), 'regioni': set(), 'province': set(), 'comuni': set()}
    accorpate = {}  # area doppione -> area già esistente con gli stessi gruppi
    for sbagliata, giusta in spostamenti.items():
        stato_giusto = gruppi.regioni[giusta][0]
        toccati['stati'] |= {gruppi.regioni[sbagliata][0], stato_giusto}
        toccati['regioni'].add(giusta)
        for area, p, c in db.execute('SELECT id, provincia, comune FROM aree WHERE regione = ?', (sbagliata,)).fetchall():
            nuova_p = nuovo_c = None
            if p:
                nome, colore = db.execute('SELECT nome, colore FROM province WHERE id = ?', (p,)).fetchone()
                nuova_p = gruppo('province', ('stato', 'regione'), (stato_giusto, giusta), nome, colore)
                toccati['province'].add(nuova_p)
            if c:
                nome, colore = db.execute('SELECT nome, colore FROM comuni WHERE id = ?', (c,)).fetchone()
                nuovo_c = gruppo('comuni', ('stato', 'regione', 'provincia'), (stato_giusto, giusta, nuova_p), nome, colore)
                toccati['comuni'].add(nuovo_c)
            esistente = db.execute('SELECT id FROM aree WHERE stato = ? AND regione = ? AND provincia IS ? AND comune IS ?',
                                   (stato_giusto, giusta, nuova_p, nuovo_c)).fetchone()
            if esistente:
                accorpate[area] = esistente[0]
                db.execute('DELETE FROM aree WHERE id = ?', (area,))
            else:
                db.execute('UPDATE aree SET stato = ?, regione = ?, provincia = ?, comune = ? WHERE id = ?',
                           (stato_giusto, giusta, nuova_p, nuovo_c, area))

    # Celle delle aree accorpate, in un solo passaggio
    if accorpate:
        db.execute('CREATE TEMP TABLE accorpate (vecchia INTEGER PRIMARY KEY, nuova INTEGER NOT NULL)')
        db.executemany('INSERT INTO accorpate VALUES (?, ?)', accorpate.items())
        db.execute('UPDATE locatori SET area = (SELECT nuova FROM accorpate WHERE vecchia = locatori.area) '
                   'WHERE area IN (SELECT vecchia FROM accorpate)')
        db.execute('DROP TABLE accorpate')

    # Gruppi rimasti senza aree
    for tabella, colonna in (('comuni', 'comune'), ('province', 'provincia'), ('regioni', 'regione')):
        db.execute(f'DELETE FROM {tabella} WHERE id NOT IN (SELECT {colonna} FROM aree WHERE {colonna} IS NOT NULL)')

    # Riquadri dei gruppi cambiati: un solo passaggio sulle celle (riquadro per area),
    # poi si uniscono le aree di ogni gruppo.
    per_area = {area: r for area, *r in db.execute(
        f'SELECT area, MIN(id / {LATO}), MAX(id / {LATO}), MIN(id % {LATO}), MAX(id % {LATO}) FROM locatori GROUP BY area')}
    riquadri = [collections.defaultdict(lambda: [LATO, -1, LATO, -1]) for _ in range(4)]
    tabelle = ('stati', 'regioni', 'province', 'comuni')
    for area, *ids in db.execute('SELECT id, stato, regione, provincia, comune FROM aree'):
        r = per_area.get(area)
        if not r:
            continue
        for livello, gid in enumerate(ids):
            if gid in toccati[tabelle[livello]]:
                q = riquadri[livello][gid]
                q[0], q[1], q[2], q[3] = min(q[0], r[0]), max(q[1], r[1]), min(q[2], r[2]), max(q[3], r[3])
    for livello, tabella in enumerate(tabelle):
        db.executemany(f'UPDATE {tabella} SET lon_min = ?, lon_max = ?, lat_min = ?, lat_max = ? WHERE id = ?',
                       [(*q, gid) for gid, q in riquadri[livello].items()])
    return toccati


def nomi_unici(nuovi, chiave_di, gruppi_esistenti):
    """Scarta i nuovi nomi che si scontrerebbero con un fratello (stesso genitore, stesso nome)."""
    occupati = collections.Counter()
    for gid, dati in gruppi_esistenti.items():
        nome = nuovi.get(gid, dati[-1])
        occupati[(chiave_di(dati), nome)] += 1
    scartati = {gid for gid, nome in nuovi.items() if occupati[(chiave_di(gruppi_esistenti[gid]), nome)] > 1}
    return {g: n for g, n in nuovi.items() if g not in scartati}, scartati


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('geonames')
    ap.add_argument('db')
    ap.add_argument('--scrivi', action='store_true')
    ap.add_argument('--rapporto')
    a = ap.parse_args()

    db = sqlite3.connect(a.db if a.scrivi else f'file:{a.db}?mode=ro', uri=not a.scrivi)
    gruppi = Gruppi(db)
    citta = leggi_citta(a.geonames)
    admin1 = leggi_admin1(a.geonames)

    # Le aree delle città si calcolano una volta e si tengono accanto al database.
    cache = a.db + '.citta_aree.json'
    aree_citta = {}
    if os.path.exists(cache) and os.path.getmtime(cache) >= os.path.getmtime(a.db):
        with open(cache) as f:
            aree_citta = {int(k): v for k, v in json.load(f).items()}
    else:
        for c in citta:
            aree_citta[c['id']] = area_della_citta(db, c['lat'], c['lon'])
        with open(cache, 'w') as f:
            json.dump(aree_citta, f)
    citta_aree = [(c, aree_citta[c['id']]) for c in citta if aree_citta.get(c['id'])]

    ids = {c['id'] for c in citta} | {gid for _, gid in admin1.values()}
    inglese, tutti, inglesi, locali, preferiti = leggi_alternativi(a.geonames, ids)
    print(f'città GeoNames: {len(citta)}, cadute su terra del reticolo: {len(citta_aree)}')

    regioni = abbina_regioni(gruppi, citta_aree, admin1, inglese, tutti, inglesi)
    comuni, province = abbina_comuni_province(gruppi, citta_aree, inglese, tutti, inglesi, locali, leggi_lingue(a.geonames))
    def accettabile(stato, vecchio, nuovo):
        return (gruppi.stati[stato] not in STATI_ESCLUSI and nuovo not in NOMI_SCARTATI
                and not solo_traslitterazione(vecchio, nuovo))
    regioni = {g: n for g, n in regioni.items() if accettabile(gruppi.regioni[g][0], gruppi.regioni[g][1], n)}
    province = {g: n for g, n in province.items() if accettabile(gruppi.province[g][0], gruppi.province[g][2], n)}
    comuni = {g: n for g, n in comuni.items() if accettabile(gruppi.comuni[g][0], gruppi.comuni[g][3], n)}
    regioni, sr = nomi_unici(regioni, lambda d: d[0], gruppi.regioni)
    province, sp = nomi_unici(province, lambda d: (d[0], d[1]), gruppi.province)
    comuni, sc = nomi_unici(comuni, lambda d: (d[0], d[1], d[2]), gruppi.comuni)
    print(f'regioni rinominate: {len(regioni)} su {len(gruppi.regioni)} (scartate per doppioni: {len(sr)})')
    print(f'province rinominate: {len(province)} su {len(gruppi.province)} (scartate: {len(sp)})')
    print(f'comuni rinominati: {len(comuni)} su {len(gruppi.comuni)} (scartati: {len(sc)})')

    righe = []
    for tabella, nuovi, dati, pos in (('regioni', regioni, gruppi.regioni, 0), ('province', province, gruppi.province, 0),
                                      ('comuni', comuni, gruppi.comuni, 0)):
        for gid, nuovo in sorted(nuovi.items(), key=lambda x: (gruppi.stati[dati[x[0]][pos]], dati[x[0]][-1])):
            righe.append((tabella, gruppi.stati[dati[gid][pos]], dati[gid][-1], nuovo))
    if a.rapporto:
        with open(a.rapporto, 'w', encoding='utf-8') as f:
            for r in righe:
                f.write('\t'.join(r) + '\n')

    spostamenti = correggi_confini(db, gruppi, print)
    if a.rapporto:
        with open(a.rapporto, 'a', encoding='utf-8') as f:
            for sbagliata, giusta in sorted(spostamenti.items(), key=lambda x: gruppi.regioni[x[0]][1]):
                f.write('\t'.join(('confine', gruppi.stati[gruppi.regioni[sbagliata][0]], gruppi.regioni[sbagliata][1],
                                    gruppi.stati[gruppi.regioni[giusta][0]])) + '\n')

    if a.scrivi:
        with db:
            # Prima i confini (usano i nomi originali per abbinare province e comuni), poi i nomi.
            applica_confini(db, gruppi, spostamenti)
            for tabella, nuovi in (('regioni', regioni), ('province', province), ('comuni', comuni)):
                db.executemany(f'UPDATE {tabella} SET nome = ? WHERE id = ?', [(n, g) for g, n in nuovi.items()
                                                                               if g not in spostamenti])
            db.execute("INSERT OR REPLACE INTO info VALUES ('nomi', 'inglesi dove esistono (GeoNames, CC BY 4.0)')")
        db.execute('VACUUM')
        print('scritto, integrità:', db.execute('PRAGMA integrity_check').fetchone()[0])
    return 0


if __name__ == '__main__':
    sys.exit(main())
