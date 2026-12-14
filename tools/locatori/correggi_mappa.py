#!/usr/bin/env python3
"""Corregge i piccoli errori della mappa nel database dei locatori (locatori.db).

    python3 tools/locatori/correggi_mappa.py [locatori.db] [--prova] [--lzma]

Serve numpy e scipy (pip install numpy scipy). Prima di cambiare il file ne fa una copia
<file>.prima-della-correzione. Con --prova dice solo cosa farebbe. Con --lzma rifà anche
locatori.db.lzma accanto al file (quello che va nel repository e nei pacchetti).

Cosa corregge:

1. Buchi. Caselle con la regione ma senza provincia (o con la provincia ma senza comune),
   in una regione (provincia) che le suddivisioni le ha: quasi sempre caselle singole lungo
   i confini, dove il centro della casella cadeva tra due poligoni GADM. Sulla mappa
   politica prendono il colore della regione e si vedono come puntini. Ogni gruppo di al
   massimo MAX_BUCO caselle prende la zona più frequente tra le caselle vicine della stessa
   regione (provincia). I gruppi più grandi sono zone davvero senza dati: restano come sono
   e vengono elencati.

2. Pezzetti staccati. Parti di una provincia (o di un comune) di al massimo MAX_PEZZETTO
   caselle, staccate dal resto, lontane dal mare e circondate da zone dello stesso stato:
   errori di rasterizzazione. Passano alla zona vicina più frequente. Le isole e i pezzi
   sulla costa restano.

3. Colori. Il programma colora una casella con la tinta dello stato e la variante (0-9)
   della suddivisione più fine che ha al dettaglio della vista; se non ce l'ha usa quella
   della regione (o della provincia). I colori vanno quindi scelti tenendo conto anche di
   questi ripieghi: due zone confinanti dello stesso stato, a qualunque dettaglio, non
   devono avere la stessa variante. Si cambia solo il colore delle zone in conflitto.

4. Riquadri lon_min/lon_max/lat_min/lat_max di regioni, province e comuni, ricalcolati.
"""
import argparse, lzma, os, shutil, sqlite3, sys, time
from collections import Counter, defaultdict

try:
    import numpy as np
    from scipy import ndimage
except ImportError:
    sys.exit('Servono numpy e scipy:  pip install numpy scipy')

L = 4320                    # caselle per lato: id = riga * L + colonna (riga = longitudine, colonna = latitudine)
MAX_BUCO = 5
MAX_PEZZETTO = 2
LIVELLI = ['stato', 'regione', 'provincia', 'comune']
TABELLE = ['stati', 'regioni', 'province', 'comuni']
VARIANTI = 10
OTTO = np.ones((3, 3), bool)
VICINI8 = [(-1, -1), (-1, 0), (-1, 1), (0, -1), (0, 1), (1, -1), (1, 0), (1, 1)]


def log(*a):
    print(*a, flush=True)


class Mappa:
    def __init__(self, db):
        self.db = db
        log('lettura delle caselle...')
        ids, aree = np.array(db.execute('select id, area from locatori').fetchall(), dtype=np.int64).T
        self.area = np.zeros(L * L, np.int32)
        self.area[ids] = aree
        self.area = self.area.reshape(L, L)
        A = np.array(db.execute('select id, stato, coalesce(regione,0), coalesce(provincia,0), coalesce(comune,0) from aree')
                     .fetchall(), dtype=np.int64)
        self.liv_area = np.zeros((A[:, 0].max() + 1, 4), np.int32)
        self.liv_area[A[:, 0]] = A[:, 1:]
        self.originale = self.area.copy()

    def livello(self, l):
        return self.liv_area[self.area, l]


def intorno(g, r, c):
    for dr, dc in VICINI8:
        rr, cc = r + dr, c + dc
        if 0 <= rr < L and 0 <= cc < L:
            yield rr, cc


def riempi_buchi(m):
    """Punto 1: caselle senza la suddivisione l, in un genitore che ne ha."""
    grandi = []
    for l in (2, 3):
        figlio, padre = m.livello(l), m.livello(l - 1)
        ha_figli = np.zeros(int(padre.max()) + 1, bool)
        ha_figli[np.unique(padre[figlio > 0])] = True
        buco = (padre > 0) & (figlio == 0) & ha_figli[padre]
        # gruppi di caselle vicine con lo stesso genitore (buchi di regioni diverse che si toccano sono gruppi diversi)
        lab0, _ = ndimage.label(buco, structure=OTTO)
        chiave = np.where(buco, lab0.astype(np.int64) * (int(padre.max()) + 1) + padre, 0)
        _, lab = np.unique(chiave, return_inverse=True)
        lab = lab.reshape(chiave.shape)          # 0 = non buco (chiave 0 è la più piccola)
        dim = np.bincount(lab.ravel())
        piccolo = buco & (dim[lab] <= MAX_BUCO)
        for i in np.nonzero(dim[1:] > MAX_BUCO)[0] + 1:
            grandi.append((l, int(dim[i]), np.argwhere(lab == i)[0]))
        da_fare = {tuple(x) for x in np.argwhere(piccolo)}
        riempite = 0
        # a giri: i gruppi di più caselle si riempiono dal bordo verso l'interno
        while da_fare:
            fatte = {}
            for r, c in da_fare:
                p = padre[r, c]
                cand = Counter()
                esempio = {}
                for rr, cc in intorno(figlio, r, c):
                    if (rr, cc) not in da_fare and padre[rr, cc] == p and figlio[rr, cc] > 0:
                        cand[figlio[rr, cc]] += 1
                        esempio.setdefault(figlio[rr, cc], (rr, cc))
                if cand:
                    scelto = max(cand.items(), key=lambda kv: (kv[1], -kv[0]))[0]
                    fatte[(r, c)] = esempio[scelto]
            if not fatte:
                break
            for (r, c), (rr, cc) in fatte.items():
                m.area[r, c] = m.area[rr, cc]
                figlio[r, c] = figlio[rr, cc]
            da_fare -= set(fatte)
            riempite += len(fatte)
        log(f'  buchi senza {LIVELLI[l]}: {riempite} caselle riempite, '
            f'{sum(1 for g in grandi if g[0] == l)} gruppi grandi lasciati')
    return grandi


def togli_pezzetti(m):
    """Punto 2: pezzetti staccati di province e comuni, lontani dal mare."""
    for l in (2, 3):
        g = m.livello(l)
        stato = m.livello(0)
        terra = stato > 0
        # vicino al mare (o fuori mappa): una delle 8 caselle intorno senza stato
        costa = ndimage.binary_dilation(~terra, structure=OTTO, border_value=1)
        cambiate = 0
        oggetti = ndimage.find_objects(g)
        for uid, sl in enumerate(oggetti, start=1):
            if sl is None:
                continue
            sl = tuple(slice(max(s.start - 1, 0), min(s.stop + 1, L)) for s in sl)
            parte = g[sl] == uid
            lab, n = ndimage.label(parte)          # 4 vicini: i pezzi che si toccano solo in diagonale sono staccati
            if n < 2:
                continue
            dim = np.bincount(lab.ravel())
            dim[0] = 0
            principale = dim.argmax()
            for i in range(1, n + 1):
                if i == principale or dim[i] > MAX_PEZZETTO:
                    continue
                celle = np.argwhere(lab == i) + [sl[0].start, sl[1].start]
                if any(costa[r, c] for r, c in celle):
                    continue
                s0 = stato[celle[0][0], celle[0][1]]
                cand, esempio, ok = Counter(), {}, True
                for r, c in celle:
                    for rr, cc in intorno(g, r, c):
                        if g[rr, cc] == uid:
                            continue
                        if stato[rr, cc] != s0:
                            ok = False
                        cand[g[rr, cc]] += 1
                        esempio.setdefault(g[rr, cc], (rr, cc))
                if not ok or not cand:
                    continue
                scelto = max(cand.items(), key=lambda kv: (kv[1], -kv[0]))[0]
                if scelto == 0:
                    continue
                rr, cc = esempio[scelto]
                for r, c in celle:
                    m.area[r, c] = m.area[rr, cc]
                    g[r, c] = scelto
                cambiate += len(celle)
        log(f'  pezzetti di {LIVELLI[l]}: {cambiate} caselle riassegnate')


def zone_effettive(m, d):
    """Al dettaglio d (1 regioni, 2 province, 3 comuni): chiave della zona colorata di ogni casella
    (livello * 10^9 + id, 0 se nessuna), come fa GeoTabelle::variante."""
    k = np.zeros((L, L), np.int64)
    for l in range(1, d + 1):
        g = m.livello(l)
        k = np.where(g > 0, l * 10**9 + g.astype(np.int64), k)
    return k


def ricolora(m, colori):
    """Punto 3. colori[tabella] = array id -> variante; cambia solo le zone in conflitto."""
    stato = m.livello(0)
    vicini = defaultdict(set)
    for d in (1, 2, 3):
        k = zone_effettive(m, d)
        for a, b, sa, sb in ((k[:-1, :], k[1:, :], stato[:-1, :], stato[1:, :]),
                             (k[:, :-1], k[:, 1:], stato[:, :-1], stato[:, 1:])):
            sel = (a != b) & (a > 0) & (b > 0) & (sa == sb)
            coppie = np.unique(np.stack([np.minimum(a[sel], b[sel]), np.maximum(a[sel], b[sel])], 1), axis=0)
            for x, y in coppie.tolist():
                vicini[x].add(y)
                vicini[y].add(x)
        del k

    def col(z):
        return int(colori[TABELLE[z // 10**9]][z % 10**9])

    def conflitti():
        return sorted({(min(x, y), max(x, y)) for x, vs in vicini.items() for y in vs if col(x) == col(y)})

    prima = conflitti()
    cambi = 0
    senza_scelta = 0
    for x, y in prima:
        if col(x) != col(y):
            continue                                   # già risolto cambiando un'altra zona
        # si cambia la zona più fine (comune prima di provincia prima di regione), a parità quella con più id
        z = max((x, y), key=lambda q: (q // 10**9, len(vicini[q]) * -1, q))
        usati = {col(v) for v in vicini[z]}
        liberi = [c for c in range(VARIANTI) if c not in usati]
        if not liberi:
            senza_scelta += 1
            continue
        colori[TABELLE[z // 10**9]][z % 10**9] = liberi[0]
        cambi += 1
    dopo = conflitti()
    log(f'  zone confinanti con la stessa variante: {len(prima)} prima, {len(dopo)} dopo ({cambi} colori cambiati'
        + (f', {senza_scelta} senza variante libera' if senza_scelta else '') + ')')
    return dopo


def riquadri(m):
    """Punto 4: lon/lat min e max (in righe/colonne) di ogni zona."""
    risultato = {}
    for l in (0, 1, 2, 3):
        g = m.livello(l)
        r = {}
        for uid, sl in enumerate(ndimage.find_objects(g), start=1):
            if sl is not None:
                r[uid] = (sl[0].start, sl[0].stop - 1, sl[1].start, sl[1].stop - 1)
        risultato[TABELLE[l]] = r
    return risultato


def main():
    qui = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('db', nargs='?', default=os.path.join(qui, '..', '..', 'locatori.db'))
    ap.add_argument('--prova', action='store_true', help='non scrive niente')
    ap.add_argument('--lzma', action='store_true', help='rifà anche locatori.db.lzma')
    a = ap.parse_args()
    percorso = os.path.abspath(a.db)
    if not os.path.exists(percorso):
        sys.exit('non trovo ' + percorso)
    t0 = time.time()
    db = sqlite3.connect(percorso)
    m = Mappa(db)
    colori = {}
    for t in TABELLE[1:]:
        c = np.zeros(db.execute(f'select max(id) from {t}').fetchone()[0] + 1, np.int64)
        for i, v in db.execute(f'select id, colore from {t}'):
            c[i] = v
        colori[t] = c
    colori_prima = {t: c.copy() for t, c in colori.items()}

    log('1) buchi')
    grandi = riempi_buchi(m)
    log('2) pezzetti staccati')
    togli_pezzetti(m)
    log('3) colori')
    restano = ricolora(m, colori)

    cambiate = np.argwhere(m.area != m.originale)
    cambi_colore = {t: np.nonzero(colori[t] != colori_prima[t])[0] for t in colori}
    log(f'\ncaselle cambiate: {len(cambiate)}; colori cambiati: '
        + ', '.join(f'{t} {len(v)}' for t, v in cambi_colore.items()))
    if grandi:
        nomi = {t: dict(db.execute(f'select id, nome from {t}')) for t in TABELLE}
        stato, regione = m.livello(0), m.livello(1)
        log(f'zone grandi senza {LIVELLI[2]}/{LIVELLI[3]} lasciate come sono ({len(grandi)}), le maggiori:')
        for l, n, (r, c) in sorted(grandi, key=lambda g: -g[1])[:10]:
            log(f'   {n:5d} caselle senza {LIVELLI[l]}: {nomi["stati"].get(int(stato[r, c]))} / '
                f'{nomi["regioni"].get(int(regione[r, c]))}, intorno a lat {c / 24 - 90:.2f} lon {r / 12 - 180:.2f}')
    if restano:
        log(f'attenzione: {len(restano)} coppie di zone confinanti restano con la stessa variante')

    if a.prova:
        log('\n--prova: nessuna modifica scritta')
        return
    copia = percorso + '.prima-della-correzione'
    if not os.path.exists(copia):
        log(f'\ncopia di sicurezza: {copia}')
        db.close()
        shutil.copy2(percorso, copia)
        db = sqlite3.connect(percorso)
    log('scrittura...')
    with db:
        db.executemany('update locatori set area = ? where id = ?',
                       ((int(m.area[r, c]), int(r) * L + int(c)) for r, c in cambiate))
        for t, idx in cambi_colore.items():
            db.executemany(f'update {t} set colore = ? where id = ?', ((int(colori[t][i]), int(i)) for i in idx))
        for t, r in riquadri(m).items():
            db.executemany(f'update {t} set lon_min = ?, lon_max = ?, lat_min = ?, lat_max = ? where id = ?',
                           ((v[0], v[1], v[2], v[3], k) for k, v in r.items()))
    ok = db.execute('pragma integrity_check').fetchone()[0]
    db.execute('vacuum')
    db.close()
    log(f'integrity_check: {ok}')
    if a.lzma:
        uscita = percorso + '.lzma'
        log('compressione di ' + uscita + ' (qualche minuto)...')
        with open(percorso, 'rb') as f, lzma.open(uscita + '.tmp', 'wb', format=lzma.FORMAT_ALONE,
                                                  preset=9 | lzma.PRESET_EXTREME) as o:
            shutil.copyfileobj(f, o, 1 << 20)
        os.replace(uscita + '.tmp', uscita)
        log(f'{uscita}: {os.path.getsize(uscita)} byte')
    log(f'fatto in {time.time() - t0:.0f} s')


if __name__ == '__main__':
    main()
