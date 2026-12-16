#!/usr/bin/env python3
"""Aggiunge al database dei locatori le isole più piccole di una casella (entità DXCC rimaste fuori).

    aggiungi_isole.py locatori.db <cartella GADM> <cartella geoBoundaries> [--prova]

Con la regola del centro (una casella è di chi contiene il suo centro) un'isola più piccola di una
casella, o con il centro della casella in mare, non ha nessuna casella. Per queste isole si prendono
invece tutte le caselle che toccano la loro terra e che nel database sono mare: nessuna casella viene
tolta a un altro stato.

Geometria: GADM 4.1 (gadm41_<ISO>_0.json, e _1 per le suddivisioni), come il resto del database.
Maldive: atolli da geoBoundaries MDV ADM2 (Government of the Republic of Maldives / OCHA ROAP,
CC BY 3.0 IGO), perché GADM non ha suddivisioni.
Serve shapely. Dopo conviene lanciare correggi_mappa.py (colori e riquadri).
"""
import argparse, json, os, re, shutil, sqlite3
import numpy as np
import shapely
from shapely.geometry import shape
from shapely.ops import unary_union

L = 4320
ISOLE = [('MDV', 'Maldives'), ('MHL', 'Marshall Islands'), ('ABW', 'Aruba'), ('AIA', 'Anguilla'),
         ('BMU', 'Bermuda'), ('GGY', 'Guernsey'), ('VGB', 'British Virgin Islands')]
# Microstati dentro un altro paese: prendono la casella che il loro territorio copre di più (tolta al vicino)
MICROSTATI = [('MCO', 'Monaco'), ('VAT', 'Vatican City'), ('GIB', 'Gibraltar'), ('SMR', 'San Marino')]
ALTEZZA = 5          # m: isole basse; nessun dato di altitudine qui


def nome_pulito(n):
    # GADM: "NA" = senza nome; alcuni nomi senza spazi ("WestEnd", "SaintGeorge's"), nel database hanno gli spazi
    if not n or n == 'NA':
        return None
    return re.sub(r'(?<=[a-z])(?=[A-Z])', ' ', n)


def leggi(percorso, campo):
    d = json.load(open(percorso, encoding='utf-8'))
    return [(nome_pulito(f['properties'].get(campo)), shape(f['geometry'])) for f in d['features']]


def microstati(db, a, stato_di, colore_stato):
    for iso, nome in MICROSTATI:
        f0 = os.path.join(a.gadm, f'gadm41_{iso}_0.json')
        if not os.path.exists(f0):
            print(f'{iso}: manca {f0}')
            continue
        terra = unary_union([g for _, g in leggi(f0, 'COUNTRY')])
        x0, y0, x1, y1 = terra.bounds
        r0, r1 = int((x0 + 180) * 12), int((x1 + 180) * 12) + 1
        c0, c1 = int((y0 + 90) * 24), int((y1 + 90) * 24) + 1
        migliore = None
        for r in range(r0, r1):
            for c in range(c0, c1):
                q = terra.intersection(shapely.box(r / 12 - 180, c / 24 - 90, (r + 1) / 12 - 180, (c + 1) / 24 - 90)).area
                if migliore is None or q > migliore[0]:
                    migliore = (q, r, c)
        q, r, c = migliore
        idc = r * L + c
        quota = q / terra.area
        ospite = stato_di.get(idc)
        # colore diverso da tutti gli stati intorno (compreso quello che lo circonda)
        vicini = {colore_stato.get(stato_di.get(((r + dr) % L) * L + c + dc)) for dr in (-1, 0, 1) for dc in (-1, 0, 1)}
        riga = db.execute('select id, colore from stati where nome = ?', (nome,)).fetchone()
        colore = riga[1] if riga and riga[1] not in vicini else next(k for k in range(1, 7) if k not in vicini)
        print(f'{iso} {nome}: casella {idc} (lat {(c + 0.5) / 24 - 90:.3f}, lon {(r + 0.5) / 12 - 180:.3f}), '
              f'{quota:.0%} del territorio, tolta a stato {ospite}; colore {colore}')
        if a.prova:
            continue
        if riga:
            sid = riga[0]
            db.execute('update stati set colore = ? where id = ?', (colore, sid))
        else:
            sid = db.execute('insert into stati (nome, colore) values (?, ?)', (nome, colore)).lastrowid
        x = db.execute('select id from aree where stato = ? and regione is null and provincia is null and comune is null',
                       (sid,)).fetchone()
        area = x[0] if x else db.execute('insert into aree (stato) values (?)', (sid,)).lastrowid
        if ospite is None:
            db.execute('insert into locatori (id, area, altezza) values (?, ?, ?)', (idc, area, ALTEZZA))
        else:
            db.execute('update locatori set area = ? where id = ?', (area, idc))
        stato_di[idc] = sid
    if not a.prova:
        db.execute("insert or replace into info (chiave, valore) values ('microstati', ?)",
                   ('GADM 4.1: una casella ciascuno (quella che coprono di più), 2026-12-16',))
        db.commit()
        print('integrity_check:', db.execute('pragma integrity_check').fetchone()[0])
    db.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('db')
    ap.add_argument('gadm')
    ap.add_argument('gb')
    ap.add_argument('--prova', action='store_true')
    ap.add_argument('--microstati', action='store_true', help='solo i microstati (cartella GADM con i loro file _0)')
    a = ap.parse_args()
    if not a.prova and not os.path.exists(a.db + '.prima-delle-isole'):
        shutil.copy2(a.db, a.db + '.prima-delle-isole')
    db = sqlite3.connect(a.db)
    presenti = np.zeros(L * L, bool)
    for (i,) in db.execute('select id from locatori'):
        presenti[i] = True
    stato_di = {}
    for i, s in db.execute('select l.id, a.stato from locatori l join aree a on a.id = l.area'):
        stato_di[i] = s
    colore_stato = dict(db.execute('select id, colore from stati'))

    if a.microstati:
        microstati(db, a, stato_di, colore_stato)
        return
    for iso, nome in ISOLE:
        f0 = os.path.join(a.gadm, f'gadm41_{iso}_0.json')
        if not os.path.exists(f0):
            print(f'{iso}: manca {f0}')
            continue
        terra = unary_union([g for _, g in leggi(f0, 'COUNTRY')])
        f1 = os.path.join(a.gadm, f'gadm41_{iso}_1.json')
        if iso == 'MDV':
            regioni = leggi(os.path.join(a.gb, 'MDV_ADM2.geojson'), 'shapeName')
        elif os.path.exists(f1):
            regioni = leggi(f1, 'NAME_1')
        else:
            regioni = []
        x0, y0, x1, y1 = terra.bounds
        r0, r1 = int((x0 + 180) * 12), int((x1 + 180) * 12) + 1
        c0, c1 = int((y0 + 90) * 24), int((y1 + 90) * 24) + 1
        rr, cc = np.meshgrid(np.arange(r0, r1), np.arange(c0, c1), indexing='ij')
        rr, cc = rr.ravel(), cc.ravel()
        caselle = shapely.box(rr / 12 - 180, cc / 24 - 90, (rr + 1) / 12 - 180, (cc + 1) / 24 - 90)
        shapely.prepare(terra)
        tocca = shapely.intersects(terra, caselle)
        ids = rr * L + cc
        nuove = tocca & ~presenti[ids]
        gia = tocca & presenti[ids]
        altri = sorted({stato_di.get(int(i)) for i in ids[gia]} - {None})
        # stato: esiste già? altrimenti nuovo, con un colore diverso dagli stati vicini
        riga = db.execute('select id from stati where nome = ?', (nome,)).fetchone()
        if riga:
            sid = riga[0]
        else:
            vicini = set()
            for i in ids[nuove]:
                r, c = divmod(int(i), L)
                for dr in range(-6, 7):
                    for dc in range(-12, 13):
                        s = stato_di.get(((r + dr) % L) * L + c + dc)
                        if s:
                            vicini.add(colore_stato.get(s))
            colore = next((k for k in range(1, 7) if k not in vicini), 1)
            sid = None if a.prova else db.execute('insert into stati (nome, colore) values (?, ?)', (nome, colore)).lastrowid
            print(f'{iso}: nuovo stato {nome} (colore {colore})')
        conta = {}
        righe = []
        for k in np.nonzero(nuove)[0]:
            casella = caselle[k]
            reg = None
            if regioni:
                migliore = max(regioni, key=lambda rg: rg[1].intersection(casella).area if rg[1].intersects(casella) else -1)
                if migliore[1].intersects(casella):
                    reg = migliore[0]
                else:     # la casella tocca la terra del paese ma nessuna suddivisione: la più vicina
                    reg = min(regioni, key=lambda rg: rg[1].distance(casella))[0]
            conta[reg] = conta.get(reg, 0) + 1
            righe.append((int(ids[k]), reg))
        print(f'{iso} {nome}: {int(nuove.sum())} caselle nuove'
              + (f', {int(gia.sum())} già di altri stati ({altri}) lasciate' if gia.any() else '')
              + (f'; regioni: {dict(sorted(conta.items(), key=lambda t: -t[1]))}' if regioni else ''))
        if a.prova:
            continue
        area_di = {}
        for idc, reg in righe:
            if reg not in area_di:
                rid = None
                if reg:
                    x = db.execute('select id from regioni where stato = ? and nome = ?', (sid, reg)).fetchone()
                    rid = x[0] if x else db.execute('insert into regioni (stato, nome) values (?, ?)', (sid, reg)).lastrowid
                x = db.execute('select id from aree where stato = ? and regione is ? and provincia is null and comune is null',
                               (sid, rid)).fetchone()
                area_di[reg] = x[0] if x else db.execute('insert into aree (stato, regione) values (?, ?)', (sid, rid)).lastrowid
            db.execute('insert into locatori (id, area, altezza) values (?, ?, ?)', (idc, area_di[reg], ALTEZZA))
            presenti[idc] = True
    if not a.prova:
        db.execute("insert or replace into info (chiave, valore) values ('isole_piccole', ?)",
                   ('GADM 4.1 (caselle che toccano la terra) + atolli Maldive geoBoundaries/OCHA CC BY 3.0 IGO, 2026-12-16',))
        db.commit()
        print('integrity_check:', db.execute('pragma integrity_check').fetchone()[0])
    db.close()


if __name__ == '__main__':
    main()
