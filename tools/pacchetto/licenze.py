#!/usr/bin/env python3
"""Prepara la cartella LICENZE per i pacchetti che contengono Qt (Windows, macOS, AppImage).

    licenze.py --qt <versione> --uscita <cartella LICENZE> [--sistema <elenco.tsv>] [--runtime <cartella>]...

Nella cartella:
  LEGGIMI.txt          cosa c'è nel pacchetto, con quali licenze, e dove sono i sorgenti
  RFLog/               licenza di RFLog e del database dei locatori
  Qt/                  testi delle licenze di Qt (LGPL v3, GPL v3...) e TERZE-PARTI.txt: il codice
                       di terzi dentro Qt (da qt_attribution.json, nel sorgente di qtbase)
  Sistema/             (AppImage) note di copyright delle librerie di sistema incluse
  Runtime/             (Windows) licenze del runtime del compilatore MinGW

Il sorgente di qtbase della versione giusta si scarica da GitHub, solo i file che servono.
--sistema: righe "file<TAB>pacchetto<TAB>versione<TAB>sorgente<TAB>versione sorgente<TAB>copyright".
"""
import argparse, json, os, shutil, subprocess, sys, tempfile

QUI = os.path.dirname(os.path.abspath(__file__))
SORGENTI_RFLOG = os.path.normpath(os.path.join(QUI, '..', '..'))


def git(*a, cwd=None):
    return subprocess.run(['git', *a], cwd=cwd, check=True, capture_output=True, text=True).stdout


def qtbase(versione, dove):
    """Clona qtbase (tag v<versione>) senza contenuti, poi prende LICENSES e i qt_attribution.json."""
    git('clone', '--quiet', '--depth', '1', '--branch', 'v' + versione, '--filter=blob:none', '--no-checkout',
        'https://github.com/qt/qtbase.git', dove)
    tutti = git('ls-tree', '-r', '--name-only', 'HEAD', cwd=dove).splitlines()
    attribuzioni = [f for f in tutti if f.endswith('qt_attribution.json')]
    # anche i file di licenza citati dalle attribuzioni (LicenseFile), nella stessa cartella
    cartelle = {os.path.dirname(f) for f in attribuzioni}
    licenze_3p = [f for f in tutti if os.path.dirname(f) in cartelle and
                  any(k in os.path.basename(f).upper() for k in ('LICENSE', 'COPYING', 'NOTICE', 'COPYRIGHT'))]
    git('sparse-checkout', 'set', '--no-cone', '/LICENSES/', *['/' + f for f in attribuzioni + licenze_3p], cwd=dove)
    git('checkout', '--quiet', cwd=dove)
    return attribuzioni


def testo_attribuzioni(dove, attribuzioni):
    righe, visti = [], set()
    for f in sorted(attribuzioni):
        # alcuni qt_attribution.json hanno a capo dentro le stringhe: strict=False li accetta
        dati = json.loads(open(os.path.join(dove, f), encoding='utf-8').read(), strict=False)
        for d in (dati if isinstance(dati, list) else [dati]):
            nome = d.get('Name', '?')
            chiave = (nome, d.get('Version', ''))
            if chiave in visti:
                continue
            visti.add(chiave)
            cr = d.get('Copyright', '')
            cr = '\n'.join(cr) if isinstance(cr, list) else cr
            righe.append('=' * 78)
            righe.append('%s %s' % (nome, d.get('Version', '')))
            if d.get('Homepage'):
                righe.append(d['Homepage'])
            righe.append('Licenza: %s' % d.get('License', '?'))
            if d.get('LicenseId'):
                righe.append('SPDX: %s' % d['LicenseId'])
            if cr:
                righe.append(cr.strip())
            # testo della licenza, se è nel sorgente
            for lf in ([d['LicenseFile']] if isinstance(d.get('LicenseFile'), str) else d.get('LicenseFiles', []) or []):
                p = os.path.join(dove, os.path.dirname(f), lf)
                if os.path.isfile(p):
                    righe.append('')
                    righe.append(open(p, encoding='utf-8', errors='replace').read().strip())
            righe.append('')
    return '\n'.join(righe) + '\n'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--qt', required=True, help='versione di Qt dentro il pacchetto, es. 6.8.3')
    ap.add_argument('--uscita', required=True)
    ap.add_argument('--sistema', help='elenco delle librerie di sistema incluse (AppImage)')
    ap.add_argument('--runtime', action='append', default=[], help='cartelle di licenze del runtime da copiare (Windows)')
    ap.add_argument('--icu', help='versione di ICU inclusa dalla distribuzione binaria di Qt (AppImage)')
    a = ap.parse_args()
    v = a.qt
    vm = '.'.join(v.split('.')[:2])
    out = a.uscita
    os.makedirs(os.path.join(out, 'RFLog'), exist_ok=True)
    for f in ('LICENSE.txt', 'LICENSE_locatoriDB.txt'):
        shutil.copy(os.path.join(SORGENTI_RFLOG, f), os.path.join(out, 'RFLog', f))

    with tempfile.TemporaryDirectory() as tmp:
        q = os.path.join(tmp, 'qtbase')
        attribuzioni = qtbase(v, q)
        shutil.copytree(os.path.join(q, 'LICENSES'), os.path.join(out, 'Qt'), dirs_exist_ok=True)
        open(os.path.join(out, 'Qt', 'TERZE-PARTI.txt'), 'w', encoding='utf-8').write(
            'Codice di terzi contenuto in Qt %s (modulo qtbase), dai file qt_attribution.json del sorgente.\n'
            'Third-party code included in Qt %s (qtbase), from the qt_attribution.json files of the source.\n\n' % (v, v)
            + testo_attribuzioni(q, attribuzioni))

    sistema = []
    if a.sistema and os.path.exists(a.sistema):
        os.makedirs(os.path.join(out, 'Sistema'), exist_ok=True)
        for riga in open(a.sistema, encoding='utf-8'):
            c = riga.rstrip('\n').split('\t')
            if len(c) < 6:
                continue
            file, pkg, ver, src, srcver, cr = c[:6]
            sistema.append((file, pkg, ver, src, srcver))
            if os.path.exists(cr) and not os.path.exists(os.path.join(out, 'Sistema', pkg + '.txt')):
                shutil.copy(cr, os.path.join(out, 'Sistema', pkg + '.txt'))
    for r in a.runtime:
        if os.path.isdir(r):
            shutil.copytree(r, os.path.join(out, 'Runtime', os.path.basename(r.rstrip('/'))), dirs_exist_ok=True)

    url_qt = 'https://download.qt.io/archive/qt/%s/%s/submodules/' % (vm, v)
    testo = [
        'RFLog - licenze / licenses',
        '',
        'RFLog: licenza BSD a 3 clausole (RFLog/LICENSE.txt).',
        'Database dei locatori: CC BY-SA 4.0 (RFLog/LICENSE_locatoriDB.txt).',
        'Sorgente di RFLog: https://github.com/DoppiaZeta/RFLog',
        '',
        'Qt %s' % v,
        '  Questo pacchetto contiene le librerie Qt %s (The Qt Company Ltd. e altri),' % v,
        '  usate con licenza GNU Lesser General Public License versione 3 (Qt/LGPL-3.0-only.txt,',
        '  che rimanda alla GPL v3: Qt/GPL-3.0-only.txt).',
        '  Le librerie Qt sono file separati (DLL, framework, .so): puoi sostituirle con una tua',
        '  versione modificata e compatibile di Qt.',
        '  Codice sorgente di Qt %s: %s' % (v, url_qt),
        '  Codice di terzi dentro Qt, con le sue licenze: Qt/TERZE-PARTI.txt',
        '',
        '  This package contains the Qt %s libraries, used under the GNU LGPL version 3.' % v,
        '  They are separate files and can be replaced with a modified, compatible version.',
        '  Qt source code: %s' % url_qt,
        '',
    ]
    if sistema:
        testo += ['Librerie di sistema incluse / bundled system libraries (Ubuntu):',
                  '  note di copyright e licenze in Sistema/<pacchetto>.txt; sorgenti su Launchpad', '']
        for file, pkg, ver, src, srcver in sorted(set(sistema)):
            testo.append('  %-34s %s %s  https://launchpad.net/ubuntu/+source/%s/%s' % (file, pkg, ver, src, srcver))
        testo.append('')
    if a.icu:
        testo += ['ICU %s (dalla distribuzione binaria di Qt / from the Qt binary distribution):' % a.icu,
                  '  licenza Unicode-3.0 (Qt/Unicode-3.0.txt); sorgente: https://github.com/unicode-org/icu/releases', '']
    if a.runtime:
        testo += ['Runtime del compilatore MinGW-w64 (libgcc, libstdc++, winpthreads): licenze in Runtime/.',
                  '  libgcc e libstdc++: GPL v3 con GCC Runtime Library Exception; winpthreads: licenza MIT/BSD.', '']
    open(os.path.join(out, 'LEGGIMI.txt'), 'w', encoding='utf-8').write('\n'.join(testo))
    print('licenze in', out, '- qt_attribution:', 'ok')


if __name__ == '__main__':
    sys.exit(main())
