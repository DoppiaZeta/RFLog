"""Calcola le caselle della striscia mancante (177°20' E - 180°) con i nomi del database.

   python3 striscia.py <cartella di questi script> <locatori.db> <cartella GADM json> <celle.json>"""
import sqlite3, sys, collections, json
sys.path.insert(0, sys.argv[1])
from gadm_carica import carica, trova
L = 4320
db = sqlite3.connect('file:%s?mode=ro' % sys.argv[2], uri=True)
geoms, attr, albero = carica(sys.argv[3], [(177.3, -90, 180, 90)])
senza = lambda s: (s or '').replace(' ', '')
# nomi del database, cercati togliendo gli spazi come fa GADM
stati = {senza(n): (i, n) for i, n in db.execute('select id, nome from stati')}
regioni = {(s, senza(n)): (i, n) for i, s, n in db.execute('select id, stato, nome from regioni')}
province = {(s, r, senza(n)): (i, n) for i, s, r, n in db.execute('select id, stato, regione, nome from province')}
celle, chiavi = {}, collections.Counter()
for riga in range(4288, L):
    lon = riga / 12 - 180 + 1 / 24
    for col in range(L):
        g = trova(geoms, attr, albero, lon, col / 24 - 90 + 1 / 48)
        if g:
            celle[riga * L + col] = g
            chiavi[g] += 1
risolte = {}
for (paese, n1, n2), n in chiavi.most_common():
    s = stati.get(senza(paese))
    r = regioni.get((s[0], senza(n1))) if s and n1 else None
    p = province.get((s[0], r[0] if r else None, senza(n2))) if s and r and n2 else None
    risolte[(paese, n1, n2)] = (s, r, p)
    print(n, (paese, n1, n2), '->', s and s[1], r and r[1], p and p[1])
json.dump({'celle': {str(k): list(v) for k, v in celle.items()}}, open(sys.argv[4], 'w'))
print('caselle di terra nuove:', len(celle))
