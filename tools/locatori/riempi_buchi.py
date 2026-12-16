#!/usr/bin/env python3
"""Riempie i buchi del database dei locatori: caselle di terra senza stato.

    riempi_buchi.py locatori.db maschere.npz [--prova] [--distanza 30]

maschere.npz viene da confronta.py --maschere (con --terra e --acqua): per ogni casella il paese
secondo geoBoundaries e se è terra per Natural Earth (laghi esclusi).

Una casella viene aggiunta se è terra sia per geoBoundaries sia per Natural Earth, non è un lago e
non è nel database. Prende la zona (stato, regione, provincia, comune) e l'altitudine della
casella del database più vicina, ma solo se quella è dello stesso paese che geoBoundaries indica
per la casella e sta entro --distanza caselle. Le altre vengono elencate e restano come sono
(per esempio un paese che nel database manca del tutto).

Dopo conviene lanciare correggi_mappa.py, che sistema colori e riquadri.
"""
import argparse, os, shutil, sqlite3, sys
from collections import Counter

import numpy as np
from scipy import ndimage

L = 4320


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('db')
    ap.add_argument('maschere')
    ap.add_argument('--prova', action='store_true')
    ap.add_argument('--distanza', type=float, default=30)
    a = ap.parse_args()

    M = np.load(a.maschere)
    paese, terra = M['paese'], M['terra']
    iso, stato_iso = list(M['iso']), list(M['stato_iso'])

    db = sqlite3.connect(a.db)
    nome_stato = {n: i for i, n in db.execute('select id, nome from stati')}
    # paese di geoBoundaries (indice 1..) -> id dello stato nel database
    atteso = np.zeros(len(iso) + 1, np.int64)
    for i, n in enumerate(stato_iso, start=1):
        atteso[i] = nome_stato.get(str(n), 0)

    area = np.zeros(L * L, np.int32)
    alt = np.zeros(L * L, np.int32)
    for i, ar, h in db.execute('select id, area, coalesce(altezza, 0) from locatori'):
        area[i] = ar
        alt[i] = h
    area, alt = area.reshape(L, L), alt.reshape(L, L)
    stato_area = dict(db.execute('select id, stato from aree'))
    sa = np.zeros(max(stato_area) + 1, np.int64)
    for k, v in stato_area.items():
        sa[k] = v

    buco = terra & (paese > 0) & (area == 0)
    print(f'caselle di terra senza stato: {int(buco.sum())}')
    # casella del database più vicina (le caselle sono larghe il doppio che alte: 5' x 2,5')
    dist, (ri, ci) = ndimage.distance_transform_edt(area == 0, sampling=(2, 1), return_indices=True)
    r, c = np.nonzero(buco)
    nr, nc = ri[r, c], ci[r, c]
    vicina = area[nr, nc]
    ok = (sa[vicina] == atteso[paese[r, c]]) & (atteso[paese[r, c]] > 0) & (dist[r, c] <= a.distanza)
    print(f'da aggiungere: {int(ok.sum())}; restano: {int((~ok).sum())}')
    scarti = Counter()
    for k in np.nonzero(~ok)[0]:
        p = paese[r[k], c[k]]
        motivo = ('paese non nel database' if atteso[p] == 0 else
                  'troppo lontano' if dist[r[k], c[k]] > a.distanza else 'vicina di un altro stato')
        scarti[(str(iso[p - 1]), motivo)] += 1
    for (i, m), n in scarti.most_common(25):
        print(f'   {i}: {n} caselle ({m})')
    aggiunte = Counter(str(iso[p - 1]) for p in paese[r[ok], c[ok]])
    print('aggiunte per paese: ' + ', '.join(f'{i} {n}' for i, n in aggiunte.most_common(30)))
    if a.prova:
        print('--prova: niente scritto')
        return
    copia = a.db + '.prima-dei-buchi'
    if not os.path.exists(copia):
        db.close()
        shutil.copy2(a.db, copia)
        print('copia di sicurezza:', copia)
        db = sqlite3.connect(a.db)
    with db:
        db.executemany('insert into locatori (id, area, altezza) values (?, ?, ?)',
                       ((int(rr) * L + int(cc), int(area[x, y]), int(alt[x, y]))
                        for rr, cc, x, y in zip(r[ok], c[ok], nr[ok], nc[ok])))
    print('integrity_check:', db.execute('pragma integrity_check').fetchone()[0])
    db.close()


if __name__ == '__main__':
    main()
