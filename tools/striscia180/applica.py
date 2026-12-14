"""Aggiunge al database dei locatori la striscia 177°20' E - 180° (celle.json, da striscia.py)."""
import sqlite3, sys, json, os, time, urllib.request, collections
L = 4320
B = sys.argv[1]; DB = sys.argv[2]
celle = {int(k): tuple(v) for k, v in json.load(open(B + '/celle.json'))['celle'].items()}

# ---------------------------------------------------------------- altitudini GEBCO 2020 (OpenTopoData)
cache_f = B + '/altezze.json'
alt = {int(k): v for k, v in json.load(open(cache_f)).items()} if os.path.exists(cache_f) else {}
manca = [i for i in sorted(celle) if i not in alt]
for n in range(0, len(manca), 100):
    pezzo = manca[n:n + 100]
    loc = '|'.join('%.5f,%.5f' % ((i % L) / 24 - 90 + 1 / 48, (i // L) / 12 - 180 + 1 / 24) for i in pezzo)
    for tentativo in range(5):
        try:
            req = urllib.request.Request('https://api.opentopodata.org/v1/gebco2020', data=json.dumps({'locations': loc}).encode(),
                                         headers={'Content-Type': 'application/json', 'User-Agent': 'rflog-db-fix'})
            r = json.load(urllib.request.urlopen(req, timeout=60))
            break
        except Exception as e:
            print('riprovo', e); time.sleep(5)
    for i, x in zip(pezzo, r['results']):
        alt[i] = x['elevation']
    json.dump(alt, open(cache_f, 'w'))
    time.sleep(1.1)
    if n % 2000 == 0: print('altitudini', n + len(pezzo), '/', len(manca), flush=True)

db = sqlite3.connect(DB)
db.execute('PRAGMA foreign_keys = ON')
senza = lambda s: (s or '').replace(' ', '')
ALIAS = {'Chukot': 'Chukotka'}                                    # nomi del database diversi da GADM
SPAZI = {'AntipodesIslands': 'Antipodes Islands', 'NewZealand': 'New Zealand', 'UnitedStates': 'United States'}

NUOVE = []          # (tabella, id) create in questo giro: il colore si sceglie alla fine

def trova_o_crea(tab, chiavi, nome):
    where = ' and '.join(f'{k} is ?' for k in chiavi) or '1'
    for i, n in db.execute(f'select id, nome from {tab} where {where}', tuple(chiavi.values())).fetchall():
        if senza(n) == senza(ALIAS.get(nome, nome)):
            return i
    nome_vero = SPAZI.get(nome, nome)
    campi = list(chiavi) + ['nome', 'colore']
    cur = db.execute(f'insert into {tab} ({", ".join(campi)}) values ({", ".join("?" * len(campi))})',
                     (*chiavi.values(), nome_vero, 0))
    NUOVE.append((tab, cur.lastrowid, nome_vero))
    return cur.lastrowid

per_chiave = collections.defaultdict(set)
for i, k in celle.items(): per_chiave[k].add(i)

aree_nuove = 0
area_di = {}
for (paese, n1, n2), insieme in sorted(per_chiave.items(), key=lambda x: -len(x[1])):
    s = trova_o_crea('stati', {}, SPAZI.get(paese, paese))
    r = trova_o_crea('regioni', {'stato': s}, n1) if n1 else None
    p = trova_o_crea('province', {'stato': s, 'regione': r}, n2) if n2 else None
    a = db.execute('select id from aree where stato=? and regione is ? and provincia is ? and comune is null', (s, r, p)).fetchone()
    if a: a = a[0]
    else:
        a = db.execute('insert into aree (stato, regione, provincia, comune) values (?,?,?,null)', (s, r, p)).lastrowid; aree_nuove += 1
    area_di[(paese, n1, n2)] = (a, s, r, p)

inserite = 0
for i, k in celle.items():
    e = alt.get(i)
    altezza = None if e is None else max(1, int(round(e)))
    db.execute('insert into locatori (id, area, altezza) values (?,?,?)', (i, area_di[k][0], altezza)); inserite += 1

# riquadri: lon = riga (id / L), lat = colonna (id % L)
for tab, pos in (('stati', 1), ('regioni', 2), ('province', 3)):
    ids = collections.defaultdict(list)
    for i, k in celle.items():
        e = area_di[k][pos]
        if e: ids[e].append(i)
    for e, lista in ids.items():
        rr = [i // L for i in lista]; cc = [i % L for i in lista]
        db.execute(f'''update {tab} set lon_min = min(coalesce(lon_min, ?), ?), lon_max = max(coalesce(lon_max, ?), ?),
                       lat_min = min(coalesce(lat_min, ?), ?), lat_max = max(coalesce(lat_max, ?), ?) where id = ?''',
                   (min(rr), min(rr), max(rr), max(rr), min(cc), min(cc), max(cc), max(cc), e))
# colori delle aree nuove: diverso da tutte le confinanti dello stesso livello (anche quelle nuove)
COLONNA = {'stati': 'stato', 'regioni': 'regione', 'province': 'provincia'}
GAMMA = {'stati': (1, 6), 'regioni': (0, 9), 'province': (0, 9)}
for tab, eid, nome in NUOVE:
    col = COLONNA[tab]
    mie = {i for (i,) in db.execute(f'select l.id from locatori l join aree a on a.id=l.area where a.{col}=?', (eid,))}
    attorno = set()
    for i in mie:
        r, c = divmod(i, L)
        for dr in (-1, 0, 1):
            for dc in (-1, 0, 1):
                if 0 <= c + dc < L:
                    j = ((r + dr) % L) * L + c + dc
                    if j not in mie: attorno.add(j)
    vicini = set()
    for j in attorno:
        x = db.execute(f'select t.colore from locatori l join aree a on a.id=l.area join {tab} t on t.id=a.{col} where l.id=?', (j,)).fetchone()
        if x: vicini.add(x[0])
    uso = collections.Counter(c for (c,) in db.execute(f'select colore from {tab}'))
    lo, hi = GAMMA[tab]
    liberi = [c for c in range(lo, hi + 1) if c not in vicini] or list(range(lo, hi + 1))
    scelto = min(liberi, key=lambda c: uso[c])
    db.execute(f'update {tab} set colore=? where id=?', (scelto, eid))
    print('NUOVO', tab, nome, 'caselle', len(mie), 'colore', scelto, 'colori confinanti', sorted(vicini))

db.execute("insert or replace into info (chiave, valore) values ('striscia_177_180', 'GADM 4.1 + GEBCO 2020, 2026-12-14')")
db.commit()
print('celle inserite', inserite, 'aree nuove', aree_nuove, 'senza altitudine', sum(1 for i in celle if alt.get(i) is None))
