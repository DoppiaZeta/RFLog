#!/usr/bin/env python3
"""Controllo periodico del database dei locatori con geoBoundaries (per il crontab).

    aggiorna_controllo.py <locatori.db.lzma> <cartella di lavoro> [--sempre]

Ogni volta:
  1. scarica l'indice di geoBoundaries (una richiesta, ~1,5 MB);
  2. riscarica solo i confini (versione semplificata) dei paesi cambiati dall'ultima volta;
  3. se è cambiato qualcosa (confini o database), o con --sempre, decomprime il database
     e lancia confronta.py: rapporto.txt (completo), riassunto.json, novita.txt (cosa è
     cambiato nel rapporto rispetto alla volta prima).

Nella cartella di lavoro: geojson/, indice.json (date dei file scaricati), locatori.db,
rapporto*.txt. Lo scaricamento usa solo la libreria standard; il confronto vuole numpy
e scipy.
"""
import argparse, hashlib, json, lzma, os, shutil, subprocess, sys, time, urllib.request

INDICE = 'https://www.geoboundaries.org/api/current/gbOpen/ALL/ALL/'
# Natural Earth (pubblico dominio): conferma che una casella è terra (i laghi no)
NATURAL_EARTH = 'https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/'
NE_TERRA = ['ne_10m_land.geojson', 'ne_10m_minor_islands.geojson']
NE_ACQUA = ['ne_10m_lakes.geojson']
QUI = os.path.dirname(os.path.abspath(__file__))
AGENTE = 'RFLog-controllo-locatori/1.0 (+https://github.com/DoppiaZeta/RFLog)'


def scarica(url, dest=None, tentativi=3):
    for t in range(tentativi):
        try:
            req = urllib.request.Request(url, headers={'User-Agent': AGENTE})
            with urllib.request.urlopen(req, timeout=300) as r:
                dati = r.read()
            if dest:
                with open(dest + '.tmp', 'wb') as f:
                    f.write(dati)
                os.replace(dest + '.tmp', dest)
            return dati
        except Exception as e:
            if t == tentativi - 1:
                raise
            print(f'  ritento {url}: {e}', flush=True)
            time.sleep(10 * (t + 1))


def impronta(percorso):
    h = hashlib.sha256()
    with open(percorso, 'rb') as f:
        for blocco in iter(lambda: f.read(1 << 20), b''):
            h.update(blocco)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('lzma', help='locatori.db.lzma da controllare (quello pubblicato)')
    ap.add_argument('lavoro')
    ap.add_argument('--sempre', action='store_true', help='rifà il confronto anche se non è cambiato niente')
    a = ap.parse_args()
    os.makedirs(os.path.join(a.lavoro, 'geojson'), exist_ok=True)
    stato_file = os.path.join(a.lavoro, 'indice.json')
    stato = json.load(open(stato_file)) if os.path.exists(stato_file) else {'file': {}, 'db': None}

    ne = os.path.join(a.lavoro, 'naturalearth')
    os.makedirs(ne, exist_ok=True)
    for f in NE_TERRA + NE_ACQUA:          # cambia raramente: si scarica solo se manca
        if not os.path.exists(os.path.join(ne, f)):
            print('Natural Earth:', f, flush=True)
            scarica(NATURAL_EARTH + f, os.path.join(ne, f))

    print('indice di geoBoundaries...', flush=True)
    indice = json.loads(scarica(INDICE))
    voluti = {}
    livelli = {}
    for x in indice:
        livelli.setdefault(x['boundaryISO'], set()).add(x.get('boundaryType'))
    for x in indice:
        # ADM0 solo per i paesi che non hanno altri livelli (piccole isole)
        if not x.get('simplifiedGeometryGeoJSON') or (x.get('boundaryType') == 'ADM0' and livelli[x['boundaryISO']] != {'ADM0'}):
            continue
        nome = f"{x['boundaryISO']}_{x['boundaryType']}.geojson"
        # cambia se cambia la versione (buildDate) o il file (l'indirizzo contiene l'impronta della versione)
        voluti[nome] = {'url': x['simplifiedGeometryGeoJSON'], 'versione': f"{x.get('buildDate')}|{x['simplifiedGeometryGeoJSON']}",
                        'anno': x.get('boundaryYearRepresented'), 'fonte': x.get('boundarySource')}

    cambiati = []
    for nome, v in sorted(voluti.items()):
        p = os.path.join(a.lavoro, 'geojson', nome)
        if stato['file'].get(nome, {}).get('versione') == v['versione'] and os.path.exists(p):
            continue
        try:
            scarica(v['url'], p)
        except Exception as e:
            print(f'  {nome}: non scaricato ({e})', flush=True)
            continue
        vecchio = stato['file'].get(nome)
        stato['file'][nome] = {'versione': v['versione'], 'anno': v['anno'], 'fonte': v['fonte']}
        cambiati.append(f"{nome} ({'nuovo' if vecchio is None else 'aggiornato'}, dati del {v['anno']}, {v['fonte']})")
    tolti = [n for n in stato['file'] if n not in voluti]
    for n in tolti:
        stato['file'].pop(n)
        try:
            os.remove(os.path.join(a.lavoro, 'geojson', n))
        except FileNotFoundError:
            pass

    db_cambiato = False
    imp = impronta(a.lzma)
    db = os.path.join(a.lavoro, 'locatori.db')
    if stato.get('db') != imp or not os.path.exists(db):
        print('database dei locatori cambiato: decompressione...', flush=True)
        with lzma.open(a.lzma) as i, open(db + '.tmp', 'wb') as o:
            shutil.copyfileobj(i, o, 1 << 20)
        os.replace(db + '.tmp', db)
        db_cambiato = True

    print(f'geoBoundaries: {len(cambiati)} file nuovi o aggiornati, {len(tolti)} tolti; '
          f'database {"cambiato" if db_cambiato else "uguale"}', flush=True)
    for c in cambiati[:50]:
        print('   ' + c)
    rapporto = os.path.join(a.lavoro, 'rapporto.txt')
    if not (cambiati or tolti or db_cambiato or a.sempre or not os.path.exists(rapporto)):
        json.dump(stato, open(stato_file, 'w'), indent=0)
        print('niente da confrontare')
        return

    riassunto = os.path.join(a.lavoro, 'riassunto.json')
    precedente = json.load(open(riassunto)) if os.path.exists(riassunto) else None
    if os.path.exists(rapporto):
        shutil.copy2(rapporto, os.path.join(a.lavoro, 'rapporto-precedente.txt'))
    r = subprocess.run([sys.executable, os.path.join(QUI, 'confronta.py'), db, os.path.join(a.lavoro, 'geojson'),
                        rapporto + '.nuovo', '--json', riassunto + '.nuovo',
                        '--terra', ','.join(os.path.join(ne, f) for f in NE_TERRA),
                        '--acqua', ','.join(os.path.join(ne, f) for f in NE_ACQUA)])
    if r.returncode != 0:
        sys.exit('confronta.py non è riuscito')
    os.replace(rapporto + '.nuovo', rapporto)
    os.replace(riassunto + '.nuovo', riassunto)
    stato['db'] = imp
    json.dump(stato, open(stato_file, 'w'), indent=0)

    # novità: righe "da guardare" e paesi con numeri cambiati rispetto alla volta prima
    nuovo = json.load(open(riassunto))
    righe = [f"Controllo del {nuovo['data']}: {nuovo['buchi']} caselle di terra senza stato "
             f"({nuovo['gruppi_buchi']} gruppi)"]
    if cambiati:
        righe.append('Confini aggiornati in geoBoundaries: ' + ', '.join(c.split(' ')[0] for c in cambiati))
    if precedente:
        prima = set(precedente.get('sospetti', []))
        nuove = [s for s in nuovo['sospetti'] if s not in prima]
        sparite = [s for s in precedente.get('sospetti', []) if s not in set(nuovo['sospetti'])]
        righe += ['Nuove cose da guardare:'] + [f'   {s}' for s in nuove] if nuove else ['Nessuna cosa nuova da guardare.']
        if sparite:
            righe += ['Non più segnalate:'] + [f'   {s}' for s in sparite]
    else:
        righe += ['Da guardare:'] + [f'   {s}' for s in nuovo['sospetti'][:40]]
    open(os.path.join(a.lavoro, 'novita.txt'), 'w', encoding='utf-8').write('\n'.join(righe) + '\n')
    print('\n'.join(righe))


if __name__ == '__main__':
    main()
