#!/usr/bin/env python3
"""Confronta il database dei locatori (locatori.db) con i confini di geoBoundaries
(https://www.geoboundaries.org, dati liberi, in gran parte CC BY 4.0).

    confronta.py locatori.db <cartella geojson> <rapporto.txt> [--json riassunto.json] [--paesi ITA,DEU]

Nella cartella ci sono i file <ISO>_ADM<n>.geojson (versione "simplified" di geoBoundaries:
li scarica aggiorna_controllo.py). Serve numpy e scipy.

Il rapporto ha tre parti:

1. BUCHI. Caselle che per geoBoundaries sono terra di un paese, con terra anche tutto intorno,
   ma nel database non hanno stato (mare o mancanti). Raggruppate, con il quadrato locatore.
   Al contrario, gruppi di caselle con uno stato nel database dove geoBoundaries ha il mare
   (lontano dalla costa).

2. PAESI. Ogni paese di geoBoundaries viene abbinato allo stato del database che copre di più
   le sue caselle (non per nome). Per regioni, province e comuni del database si cerca il
   livello di geoBoundaries che corrisponde meglio (i livelli non hanno lo stesso numero:
   per l'Italia ADM2 sono le regioni, ADM3 le province). Le zone si abbinano una a una se
   ognuna è la maggiore dell'altra.
   - zone solo nel database o solo in geoBoundaries: unite, divise, nuove (aggiornamenti);
   - caselle nella zona sbagliata lontano dai confini: errori probabili del database.

3. Paesi senza corrispondenza o con differenze grandi, in testa.

Le caselle: griglia 4320 x 4320, riga = longitudine (5'), colonna = latitudine (2,5');
una casella appartiene alla zona che contiene il suo centro, come nel database.
"""
import argparse, json, math, os, re, sqlite3, sys, time, unicodedata
from collections import Counter, defaultdict

import numpy as np
from scipy import ndimage

L = 4320
LIVELLI = ['stato', 'regione', 'provincia', 'comune']
TABELLE = ['stati', 'regioni', 'province', 'comuni']
OTTO = np.ones((3, 3), bool)
MIN_BUCO = 3          # caselle minime di un buco da segnalare
MIN_ERRORE = 3        # caselle minime di un gruppo nella zona sbagliata


def log(*a):
    print(*a, file=sys.stderr, flush=True)


# ------------------------------------------------------------------ database

def carica_db(percorso):
    db = sqlite3.connect('file:%s?mode=ro' % percorso, uri=True)
    A = np.array(db.execute('select id, stato, coalesce(regione,0), coalesce(provincia,0), coalesce(comune,0) from aree')
                 .fetchall(), dtype=np.int64)
    liv_area = np.zeros((A[:, 0].max() + 1, 4), np.int32)
    liv_area[A[:, 0]] = A[:, 1:]
    area = np.zeros(L * L, np.int32)
    cur = db.execute('select id, area from locatori')
    while True:
        righe = cur.fetchmany(500000)
        if not righe:
            break
        x = np.array(righe, dtype=np.int64)
        area[x[:, 0]] = x[:, 1]
    area = area.reshape(L, L)
    griglie = [liv_area[area, l] for l in range(4)]
    nomi = [dict(db.execute(f'select id, nome from {t}')) for t in TABELLE]
    db.close()
    return griglie, nomi


# ------------------------------------------------------------------ geoBoundaries

def anelli(geom):
    """[(esterno, [buchi])] di un Polygon/MultiPolygon GeoJSON."""
    if geom is None:
        return []
    if geom['type'] == 'Polygon':
        return [(geom['coordinates'][0], geom['coordinates'][1:])]
    if geom['type'] == 'MultiPolygon':
        return [(p[0], p[1:]) for p in geom['coordinates']]
    if geom['type'] == 'GeometryCollection':
        return [x for g in geom['geometries'] for x in anelli(g)]
    return []


def in_griglia(anello):
    # coordinate continue: x = (lon+180)*12, y = (lat+90)*24; il centro della casella (r, c) è (r+0.5, c+0.5):
    # si sposta di mezza casella, così il centro diventa (r, c)
    return [((lon + 180.0) * 12.0 - 0.5, (lat + 90.0) * 24.0 - 0.5) for lon, lat, *_ in anello]


def srotola(anello, vicino_a=None):
    """Anelli che attraversano l'antimeridiano: un salto di più di 180° tra due punti vicini vuol dire che
    l'anello passa dall'altra parte; si toglie il salto (x può uscire da 0..L, poi si riporta con il modulo).
    Non basta guardare la larghezza totale: l'Eurasia è larga davvero più di 180°."""
    out, spost = [], 0.0
    px = None
    for x, y in anello:
        if px is not None:
            if x - px > L / 2:
                spost -= L
            elif px - x > L / 2:
                spost += L
        px = x
        out.append((x + spost, y))
    if spost != 0:                            # gira intorno al polo (Antartide): non si chiude, resta com'è
        out = list(anello)
    if vicino_a is not None and out:          # un buco va dalla stessa parte del suo esterno
        m = sum(p[0] for p in out) / len(out)
        k = round((vicino_a - m) / L)
        out = [(x + k * L, y) for x, y in out]
    return out


def celle_dentro(anelli_xy):
    """Caselle con il centro dentro il poligono (regola pari-dispari su tutti gli anelli: i buchi si
    tolgono da soli). Coordinate già spostate di mezza casella: il centro della casella (r, c) è (r, c).
    Scansione per righe di latitudine, tutto con numpy. Restituisce (x, y) delle caselle."""
    X1, Y1, X2, Y2 = [], [], [], []
    for a in anelli_xy:
        a = np.asarray(a, dtype=np.float64)
        if len(a) < 3:
            continue
        b = np.roll(a, -1, axis=0)
        X1.append(a[:, 0]); Y1.append(a[:, 1]); X2.append(b[:, 0]); Y2.append(b[:, 1])
    if not X1:
        return np.zeros(0, np.int64), np.zeros(0, np.int64)
    X1, Y1, X2, Y2 = map(np.concatenate, (X1, Y1, X2, Y2))
    # ogni lato taglia le righe y (intere) con min(y1,y2) <= y < max(y1,y2)
    y0 = np.ceil(np.minimum(Y1, Y2)).astype(np.int64)
    y1 = np.ceil(np.maximum(Y1, Y2)).astype(np.int64) - 1
    y0 = np.maximum(y0, 0)
    y1 = np.minimum(y1, L - 1)
    n = np.maximum(y1 - y0 + 1, 0)
    sel = n > 0
    if not sel.any():
        return np.zeros(0, np.int64), np.zeros(0, np.int64)
    X1, Y1, X2, Y2, y0, n = X1[sel], Y1[sel], X2[sel], Y2[sel], y0[sel], n[sel]
    lato = np.repeat(np.arange(len(n)), n)
    ys = y0[lato] + (np.arange(n.sum()) - np.repeat(np.cumsum(n) - n, n))
    xs = X1[lato] + (ys - Y1[lato]) * (X2[lato] - X1[lato]) / (Y2[lato] - Y1[lato])
    o = np.lexsort((xs, ys))
    ys, xs = ys[o], xs[o]
    # a coppie sulla stessa riga: dentro le x intere con xa <= x < xb
    ya, xa, xb = ys[0::2], np.ceil(xs[0::2]).astype(np.int64), np.ceil(xs[1::2]).astype(np.int64) - 1
    lun = np.maximum(xb - xa + 1, 0)
    cx = np.repeat(xa, lun) + (np.arange(lun.sum()) - np.repeat(np.cumsum(lun) - lun, lun))
    cy = np.repeat(ya, lun)
    return cx, cy


def rasterizza(percorso):
    """Legge un geojson e restituisce (unita, nomi): unita = array LxL int32 (0 = niente, i = feature i).
    Una casella appartiene alla feature che contiene il suo centro, come nel database."""
    dati = json.load(open(percorso, encoding='utf-8'))
    unita = np.zeros((L, L), np.int32)
    nomi = [None]
    for f in dati.get('features', []):
        nomi.append((f.get('properties') or {}).get('shapeName') or '?')
        idx = len(nomi) - 1
        for esterno, buchi in anelli(f.get('geometry')):
            if len(esterno) < 3:
                continue
            e = srotola(in_griglia(esterno))
            meta = sum(p[0] for p in e) / len(e)
            bb = [srotola(in_griglia(b), meta) for b in buchi if len(b) >= 3]
            cx, cy = celle_dentro([e] + bb)
            if len(cx):
                unita[cx % L, cy] = idx
    return unita, nomi


# ------------------------------------------------------------------ utilità

def locatore(lat, lon):
    lon += 180
    lat += 90
    s = chr(65 + int(lon // 20)) + chr(65 + int(lat // 10))
    s += str(int(lon % 20 // 2)) + str(int(lat % 10))
    s += chr(97 + int(lon % 2 * 12)) + chr(97 + int(lat % 1 * 24))
    return s.upper()[:4] + s[4:]


def centro(celle):
    r, c = celle.mean(axis=0)
    return (c + 0.5) / 24 - 90, (r + 0.5) / 12 - 180


def gruppi(maschera, minimo):
    """[(caselle, array di celle)] dei gruppi connessi di almeno `minimo` caselle, dal più grande."""
    lab, n = ndimage.label(maschera, structure=OTTO)
    if not n:
        return []
    dim = np.bincount(lab.ravel())
    dim[0] = 0
    sel = np.nonzero(dim >= minimo)[0]
    sel = sel[np.argsort(-dim[sel])]
    oggetti = ndimage.find_objects(lab)
    out = []
    for i in sel:
        sl = oggetti[i - 1]
        celle = np.argwhere(lab[sl] == i) + [sl[0].start, sl[1].start]
        out.append((int(dim[i]), celle))
    return out


def normalizza(nome):
    n = unicodedata.normalize('NFKD', str(nome)).encode('ascii', 'ignore').decode().lower()
    n = re.sub(r"\b(provincia|province|region|regione|county|district|municipality|oblast|rayon|department|"
               r"departement|state|of|di|del|della|de|la|le|the|city|citta|metropolitana)\b", ' ', n)
    return re.sub(r'[^a-z0-9]+', '', n)


def corrispondenza(a, b):
    """a, b: etichette (stesse caselle, entrambe > 0). Restituisce (punteggio, coppie a->b, conteggi)."""
    chiave = a.astype(np.int64) * (1 << 31) + b
    k, n = np.unique(chiave, return_counts=True)
    ka, kb = k >> 31, k & ((1 << 31) - 1)
    # maggiore b per ogni a e maggiore a per ogni b
    migliore_b, migliore_a = {}, {}
    for x, y, c in zip(ka.tolist(), kb.tolist(), n.tolist()):
        if c > migliore_b.get(x, (0, 0))[1]:
            migliore_b[x] = (y, c)
        if c > migliore_a.get(y, (0, 0))[1]:
            migliore_a[y] = (x, c)
    coppie = {x: y for x, (y, c) in migliore_b.items() if migliore_a.get(y, (0,))[0] == x}
    buone = sum(c for x, (y, c) in migliore_b.items() if x in coppie)
    tot_a = Counter(dict(zip(*np.unique(a, return_counts=True))))
    tot_b = Counter(dict(zip(*np.unique(b, return_counts=True))))
    return buone / max(len(a), 1), coppie, tot_a, tot_b


# ------------------------------------------------------------------ confronto

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('db')
    ap.add_argument('cartella')
    ap.add_argument('rapporto')
    ap.add_argument('--json')
    ap.add_argument('--terra', help='geojson di terra indipendenti (Natural Earth land, minor islands), separati da virgola:'
                                    ' un buco è "vero" solo se è terra anche lì')
    ap.add_argument('--acqua', help='geojson di laghi (Natural Earth lakes), separati da virgola: tolti dalla terra di --terra')
    ap.add_argument('--maschere', help='salva qui (npz) le maschere per riempi_buchi.py: paese di geoBoundaries e terra')
    ap.add_argument('--paesi', help='solo questi ISO (per le prove); i buchi restano sul mondo intero')
    a = ap.parse_args()
    t0 = time.time()

    log('database...')
    G, NOMI = carica_db(a.db)
    stato_db = G[0]

    file = defaultdict(dict)
    for f in os.listdir(a.cartella):
        m = re.fullmatch(r'([A-Z]{3})_ADM(\d)\.geojson', f)
        if m:
            file[m.group(1)][int(m.group(2))] = os.path.join(a.cartella, f)
    paesi = sorted(file)
    log(f'{len(paesi)} paesi in geoBoundaries')

    terra_rif = np.zeros((L, L), np.int16)          # indice del paese di riferimento (1..)
    righe_paesi, riassunto = [], {}
    sospetti = []                                  # (gravità, testo) per la testa del rapporto
    nomi_iso = {}

    for ip, iso in enumerate(paesi, start=1):
        # ADM0 solo per i paesi che in geoBoundaries non hanno altro (piccole isole): basta per stato e buchi
        livelli = sorted(k for k in file[iso] if k >= 1) or sorted(file[iso])
        if not livelli:
            continue
        rast = {}
        try:
            for k in livelli:
                rast[k] = rasterizza(file[iso][k])
        except Exception as e:  # un file rovinato non ferma tutto
            righe_paesi.append(f'\n== {iso}: errore nella lettura ({e})')
            continue
        base = rast[livelli[0]][0] > 0
        terra_rif[base & (terra_rif == 0)] = ip
        if a.paesi and iso not in a.paesi.split(','):
            continue
        n_rif = int(base.sum())
        if not n_rif:
            continue
        st = stato_db[base]
        conta = Counter(st[st > 0].tolist())
        if not conta:
            righe_paesi.append(f'\n== {iso}: nessuna casella del database ({n_rif} caselle in geoBoundaries)')
            sospetti.append((n_rif, f'{iso}: manca del tutto nel database ({n_rif} caselle)'))
            continue
        sid, n_sid = conta.most_common(1)[0]
        nome_stato = NOMI[0].get(sid, '?')
        nomi_iso[iso] = nome_stato
        dentro = base & (stato_db == sid)
        senza = int((st == 0).sum())
        altro = int(((st > 0) & (st != sid)).sum())
        tot_db = int((stato_db == sid).sum())
        r = [f'\n== {iso} = {nome_stato}: geoBoundaries {n_rif} caselle, database {tot_db}; '
             f'in comune {int(dentro.sum())}, senza stato nel database {senza}, di un altro stato {altro}']
        info = {'stato': nome_stato, 'caselle_rif': n_rif, 'caselle_db': tot_db, 'senza_stato': senza, 'altro_stato': altro,
                'livelli': {}}
        if altro > max(50, 0.05 * n_rif):
            altri = Counter(st[(st > 0) & (st != sid)].tolist()).most_common(3)
            r.append('   caselle di altri stati nel database: ' + ', '.join(f'{NOMI[0].get(s, s)} {n}' for s, n in altri))

        for d in ((1, 2, 3) if livelli[0] >= 1 else ()):     # con il solo ADM0 non ci sono suddivisioni da confrontare
            dbl = G[d][dentro]
            if not (dbl > 0).any():
                continue
            # livello di geoBoundaries che corrisponde meglio
            migliore = None
            for k in livelli:
                gbl = rast[k][0][dentro]
                sel = (dbl > 0) & (gbl > 0)
                if sel.sum() < 10:
                    continue
                p, coppie, ta, tb = corrispondenza(dbl[sel], gbl[sel])
                if migliore is None or p > migliore[1]:
                    migliore = (k, p, coppie, ta, tb, sel)
            if migliore is None:
                continue
            k, p, coppie, ta, tb, sel = migliore
            nomi_gb = rast[k][1]
            r.append(f'   {LIVELLI[d]}: corrisponde a ADM{k} per il {p:.0%} delle caselle; '
                     f'{len(ta)} nel database, {len(tb)} in geoBoundaries, {len(coppie)} abbinate una a una')
            info['livelli'][LIVELLI[d]] = {'adm': k, 'corrispondenza': round(p, 3), 'db': len(ta), 'gb': len(tb),
                                           'abbinate': len(coppie)}
            if p < 0.6:
                r.append('      corrispondenza debole: probabilmente divisioni diverse, nessun dettaglio')
                continue
            abbinati_b = set(coppie.values())
            solo_db = sorted(((n, x) for x, n in ta.items() if x not in coppie), reverse=True)
            solo_gb = sorted(((n, y) for y, n in tb.items() if y not in abbinati_b), reverse=True)
            if solo_db:
                r.append(f'      solo nel database ({len(solo_db)}): ' +
                         ', '.join(f'{NOMI[d].get(x, x)} ({n})' for n, x in solo_db[:12]) + (' ...' if len(solo_db) > 12 else ''))
            if solo_gb:
                r.append(f'      solo in geoBoundaries ({len(solo_gb)}): ' +
                         ', '.join(f'{nomi_gb[y]} ({n})' for n, y in solo_gb[:12]) + (' ...' if len(solo_gb) > 12 else ''))
            diversi = [(NOMI[d].get(x, '?'), nomi_gb[y]) for x, y in coppie.items()
                       if normalizza(NOMI[d].get(x, '')) != normalizza(nomi_gb[y])]
            if diversi and d <= 2:
                r.append(f'      nomi diversi ({len(diversi)}): ' +
                         ', '.join(f'{x} = {y}' for x, y in sorted(diversi)[:15]) + (' ...' if len(diversi) > 15 else ''))
            # caselle nella zona sbagliata, lontano dai confini di geoBoundaries
            gb_full = rast[k][0]
            db_full = np.where(dentro, G[d], 0)
            atteso = np.zeros(gb_full.max() + 1, np.int64)
            for x, y in coppie.items():
                atteso[y] = x
            confine = np.zeros((L, L), bool)
            for sh in ((1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (1, -1), (-1, 1), (-1, -1)):
                confine |= np.roll(gb_full, sh, (0, 1)) != gb_full
            sbagliate = dentro & (db_full > 0) & (gb_full > 0) & (atteso[gb_full] > 0) & \
                        (db_full != atteso[gb_full]) & ~confine
            gr = gruppi(sbagliate, MIN_ERRORE)
            n_sb = int(sbagliate.sum())
            info['livelli'][LIVELLI[d]]['sbagliate'] = n_sb
            if gr:
                r.append(f'      caselle nella zona sbagliata, lontano dai confini: {n_sb}; gruppi maggiori:')
                for n, celle in gr[:8]:
                    lat, lon = centro(celle)
                    rr, cc = celle[0]
                    r.append(f'         {n:4d} caselle a {locatore(lat, lon)} ({lat:.2f}, {lon:.2f}): nel database '
                             f'{NOMI[d].get(int(db_full[rr, cc]), "?")}, per geoBoundaries {nomi_gb[gb_full[rr, cc]]}')
                if gr[0][0] >= 20:
                    sospetti.append((gr[0][0], f'{iso} {LIVELLI[d]}: {gr[0][0]} caselle nella zona sbagliata'))
            if solo_gb and solo_gb[0][0] >= 50 and d <= 2:
                sospetti.append((solo_gb[0][0], f'{iso} {LIVELLI[d]}: {len(solo_gb)} zone solo in geoBoundaries '
                                                f'(es. {nomi_gb[solo_gb[0][1]]})'))
        righe_paesi.extend(r)
        riassunto[iso] = info
        log(f'  {iso} {nome_stato}  ({time.time() - t0:.0f} s)')

    # ---------------------------------------------------------------- buchi (mondo intero)
    log('buchi...')
    terra = terra_rif > 0
    # terra anche tutto intorno: niente falsi allarmi lungo le coste (geometrie semplificate)
    interna = ndimage.binary_erosion(terra, structure=OTTO, border_value=0)
    buco = interna & (stato_db == 0)
    conferma = None
    if a.terra:
        conferma = np.zeros((L, L), bool)
        for f in a.terra.split(','):
            conferma |= rasterizza(f)[0] > 0
        for f in (a.acqua.split(',') if a.acqua else []):
            conferma &= ~(rasterizza(f)[0] > 0)
    vero = buco & conferma if conferma is not None else buco
    righe_buchi = []
    nb = gruppi(vero, MIN_BUCO)
    righe_buchi.append(f'Caselle di terra senza stato nel database: {int(vero.sum())}, in {len(nb)} gruppi di almeno {MIN_BUCO}'
                       + (' (terra sia per geoBoundaries sia per Natural Earth)' if conferma is not None else ''))
    if conferma is not None:
        acqua = buco & ~conferma
        righe_buchi.append(f'   (altre {int(acqua.sum())} caselle sono dentro i confini di geoBoundaries ma acqua per Natural Earth:'
                           ' lagune, fiordi, laghi, golfi; non contate)')
    for n, celle in nb[:60]:
        lat, lon = centro(celle)
        rr, cc = celle[0]
        iso = paesi[terra_rif[rr, cc] - 1]
        righe_buchi.append(f'   {n:5d} caselle a {locatore(lat, lon)} ({lat:7.2f}, {lon:8.2f})  {iso} {nomi_iso.get(iso, "")}')
        if n >= 20:
            sospetti.append((n, f'buco di {n} caselle a {locatore(lat, lon)} ({iso})'))
    mare = ndimage.binary_erosion(~terra, structure=OTTO, border_value=1)
    extra = mare & (stato_db > 0)
    if conferma is not None:
        # mare anche per Natural Earth (che conta come terra anche l'Antartide e i laghi): resta solo il mare vero
        extra &= ~ndimage.binary_dilation(conferma, structure=OTTO)
    if conferma is not None:
        # terra per Natural Earth (anche tutto intorno), fuori dai paesi di geoBoundaries, senza stato nel database
        fuori = ndimage.binary_erosion(conferma, structure=OTTO, border_value=0) & ~terra & (stato_db == 0)
        nf = gruppi(fuori, MIN_BUCO)
        righe_buchi.append(f'Terra per Natural Earth fuori dai paesi di geoBoundaries, senza stato nel database: '
                           f'{int(fuori.sum())} caselle, in {len(nf)} gruppi di almeno {MIN_BUCO}')
        for n, celle in nf[:20]:
            lat, lon = centro(celle)
            righe_buchi.append(f'   {n:5d} caselle a {locatore(lat, lon)} ({lat:7.2f}, {lon:8.2f})')
            if n >= 20:
                sospetti.append((n, f'terra senza stato: {n} caselle a {locatore(lat, lon)}'))
    ne = gruppi(extra, MIN_BUCO)
    righe_buchi.append(f'Caselle con uno stato nel database dove geoBoundaries ' +
                       ('e Natural Earth hanno' if conferma is not None else 'ha') + f' mare: {int(extra.sum())}, '
                       f'in {len(ne)} gruppi di almeno {MIN_BUCO}')
    for n, celle in ne[:20]:
        lat, lon = centro(celle)
        rr, cc = celle[0]
        righe_buchi.append(f'   {n:5d} caselle a {locatore(lat, lon)} ({lat:7.2f}, {lon:8.2f})  '
                           f'{NOMI[0].get(int(stato_db[rr, cc]), "?")}')

    if a.maschere:
        np.savez_compressed(a.maschere, paese=terra_rif, iso=np.array(paesi),
                            terra=conferma if conferma is not None else terra,
                            stato_iso=np.array([nomi_iso.get(i, '') for i in paesi]))
    testa = [f'Controllo del database dei locatori con geoBoundaries - {time.strftime("%Y-%m-%d %H:%M")}',
             f'database: {a.db}', '']
    if sospetti:
        testa.append('DA GUARDARE (dal più grande):')
        testa += [f'   {t}' for n, t in sorted(sospetti, reverse=True)[:40]]
    else:
        testa.append('Niente di grosso da guardare.')
    testo = '\n'.join(testa + ['', '#' * 78, 'BUCHI', ''] + righe_buchi + ['', '#' * 78, 'PAESI'] + righe_paesi) + '\n'
    open(a.rapporto, 'w', encoding='utf-8').write(testo)
    if a.json:
        json.dump({'data': time.strftime('%Y-%m-%d %H:%M'), 'buchi': int(vero.sum()), 'gruppi_buchi': len(nb),
                   'sospetti': [t for n, t in sorted(sospetti, reverse=True)], 'paesi': riassunto},
                  open(a.json, 'w', encoding='utf-8'), ensure_ascii=False, indent=1)
    log(f'rapporto: {a.rapporto} ({time.time() - t0:.0f} s)')


if __name__ == '__main__':
    main()
