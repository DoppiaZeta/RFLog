// Conversione del vecchio locatori_fine.db (una tabella con tutti i nomi ripetuti
// su ogni cella e trigger SQL per colori e coordinate) nel formato normalizzato
// letto da GeoDB (versione 2). Usata dall'app al primo avvio e da tools/convertidb.
//
// Cosa fa, oltre a cambiare struttura:
//  - i segnaposto "-", "NA", "?" usati come nome diventano "nessun valore";
//  - lat/lon non vengono salvati: si ricavano dal locatore;
//  - un solo colore per gruppo (il più usato fra le sue celle);
//  - ricolora i gruppi che hanno lo stesso colore di un vicino, in modo che
//    sulla mappa politica ogni confine sia visibile;
//  - scrive nel log un rapporto sulle anomalie trovate.

#include "geoconversione.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTextStream>
#include <QVariant>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

#include "geodb.h"
#include <QUuid>

namespace {

constexpr int N = GeoDB::Lato;
constexpr qint16 AltezzaNulla = std::numeric_limits<qint16>::min();

struct ErroreConversione {
    QString messaggio;
};

[[noreturn]] void esci(const QString &msg) {
    throw ErroreConversione{msg};
}

void esegui(QSqlQuery &q, const QString &sql) {
    if (!q.exec(sql))
        esci(sql + " -> " + q.lastError().text());
}

QString pulisci(const QString &s, int &segnaposti) {
    const QString t = s.trimmed();
    if (t == QLatin1String("-") || t == QLatin1String("NA") || t == QLatin1String("?")) {
        segnaposti++;
        return QString();
    }
    return t;
}

QString locatore(int lon, int lat) {
    return GeoDB::locatoreCella(lon * N + lat);
}

void convertiInterno(const QString &origine, const QString &destinazione, QTextStream &out) {
    if (!QFile::exists(origine))
        esci("file non trovato: " + origine);
    if (QFile::exists(destinazione))
        esci("il file di destinazione esiste già: " + destinazione);

    QElapsedTimer cronometro;
    cronometro.start();
    auto tempo = [&]() { return QString::number(cronometro.elapsed() / 1000.0, 'f', 1) + " s"; };

    // ------------------------------------------------------------ lettura
    const QString nomeVecchio = "conversione_vecchio_" + QUuid::createUuid().toString(QUuid::Id128);
    const QString nomeNuovo = "conversione_nuovo_" + QUuid::createUuid().toString(QUuid::Id128);
    struct Chiusura {
        QStringList nomi;
        ~Chiusura() { for (const QString &n : nomi) QSqlDatabase::removeDatabase(n); }
    } chiusura{{nomeVecchio, nomeNuovo}};

    QSqlDatabase vecchio = QSqlDatabase::addDatabase("QSQLITE", nomeVecchio);
    vecchio.setDatabaseName(origine);
    vecchio.setConnectOptions("QSQLITE_OPEN_READONLY");
    if (!vecchio.open())
        esci(vecchio.lastError().text());

    GeoTabelle t;
    for (auto &v : t.gruppi)
        v.resize(1);
    t.aree.resize(1);

    std::vector<qint32> areaCella(size_t(N) * N, 0);
    std::vector<qint16> altezzaCella(size_t(N) * N, AltezzaNulla);
    QVector<std::array<int, 16>> votiColore[4];
    for (auto &v : votiColore)
        v.resize(1);

    int segnaposti[4] = {0, 0, 0, 0};
    int celle = 0, altezzeNulle = 0, altezzeFuoriScala = 0;

    {
        QSqlQuery q(vecchio);
        q.setForwardOnly(true);
        esegui(q, "SELECT locatore, stato, regione, provincia, comune, altezza, "
                  "colore_stato, colore_regione, colore_provincia, colore_comune FROM locatori");
        while (q.next()) {
            const int id = GeoDB::idCella(q.value(0).toString());
            if (id < 0) {
                out << "  locatore non valido ignorato: " << q.value(0).toString() << Qt::endl;
                continue;
            }
            const int lon = id / N, lat = id % N;

            QString nomi[4];
            for (int l = 0; l < 4; l++)
                nomi[l] = pulisci(q.value(1 + l).toString(), segnaposti[l]);
            if (nomi[0].isEmpty()) {
                out << "  cella senza stato ignorata: " << q.value(0).toString() << Qt::endl;
                continue;
            }

            GeoTabelle::Area area;
            qint32 genitori[3] = {0, 0, 0};
            for (int l = 0; l < 4; l++) {
                if (nomi[l].isEmpty())
                    continue;
                const QString k = GeoTabelle::chiaveGruppo(l, genitori, nomi[l]);
                qint32 g = t.indiceGruppi[l].value(k, 0);
                if (!g) {
                    g = t.gruppi[l].size();
                    GeoTabelle::Gruppo nuovo;
                    nuovo.nome = nomi[l];
                    for (int p = 0; p < l; p++)
                        nuovo.genitore[p] = genitori[p];
                    t.gruppi[l].append(nuovo);
                    t.indiceGruppi[l].insert(k, g);
                    votiColore[l].append(std::array<int, 16>{});
                }
                t.gruppi[l][g].allarga(lon, lat);
                const int c = qBound(0, q.value(6 + l).toInt(), 15);
                votiColore[l][g][c]++;
                area.id[l] = g;
                if (l < 3)
                    genitori[l] = g;
            }

            const QString ka = GeoTabelle::chiaveArea(area);
            qint32 a = t.indiceAree.value(ka, 0);
            if (!a) {
                a = t.aree.size();
                t.aree.append(area);
                t.indiceAree.insert(ka, a);
            }
            areaCella[id] = a;

            if (q.value(5).isNull()) {
                altezzeNulle++;
            } else {
                const double h = q.value(5).toDouble();
                if (h < -500 || h > 9000)
                    altezzeFuoriScala++;
                altezzaCella[id] = static_cast<qint16>(qBound(-500.0, std::round(h), 9000.0));
            }
            celle++;
        }
    }
    vecchio.close();

    out << "Lette " << celle << " celle in " << tempo() << Qt::endl;
    out << "  gruppi: " << t.gruppi[0].size() - 1 << " stati, " << t.gruppi[1].size() - 1 << " regioni, "
        << t.gruppi[2].size() - 1 << " province, " << t.gruppi[3].size() - 1 << " comuni; "
        << t.aree.size() - 1 << " aree" << Qt::endl;
    out << "  segnaposti trasformati in 'nessun valore': regione " << segnaposti[1] << ", provincia "
        << segnaposti[2] << ", comune " << segnaposti[3] << Qt::endl;
    out << "  altezze mancanti: " << altezzeNulle << ", fuori scala: " << altezzeFuoriScala << Qt::endl;

    // ------------------------------------------------- colore per gruppo
    const char *nomiLivello[4] = {"stati", "regioni", "province", "comuni"};
    for (int l = 0; l < 4; l++) {
        int incoerenti = 0;
        for (int g = 1; g < t.gruppi[l].size(); g++) {
            const auto &v = votiColore[l][g];
            int migliore = 0, usati = 0;
            for (int c = 0; c < 16; c++) {
                if (v[c] > 0)
                    usati++;
                if (v[c] > v[migliore])
                    migliore = c;
            }
            if (usati > 1)
                incoerenti++;
            t.gruppi[l][g].colore = static_cast<quint8>(migliore);
        }
        out << "  " << nomiLivello[l] << " con celle di colori diversi (unificati al più usato): " << incoerenti << Qt::endl;
    }

    // ---------------------------------------------- anomalie geometriche
    {
        int isolate = 0, enclavi = 0;
        QStringList esempiEnclavi;
        for (int lon = 0; lon < N; lon++) {
            for (int lat = 1; lat < N - 1; lat++) {
                const qint32 a = areaCella[size_t(lon) * N + lat];
                if (!a)
                    continue;
                const qint32 v[4] = {
                    areaCella[size_t((lon + N - 1) % N) * N + lat],
                    areaCella[size_t((lon + 1) % N) * N + lat],
                    areaCella[size_t(lon) * N + lat - 1],
                    areaCella[size_t(lon) * N + lat + 1]};
                if (!v[0] && !v[1] && !v[2] && !v[3]) {
                    isolate++;
                    continue;
                }
                const qint32 s = t.aree[a].id[0];
                bool tuttiAltro = true;
                qint32 altro = 0;
                for (qint32 b : v) {
                    if (!b) { tuttiAltro = false; break; }
                    const qint32 sb = t.aree[b].id[0];
                    if (sb == s || (altro && sb != altro)) { tuttiAltro = false; break; }
                    altro = sb;
                }
                if (tuttiAltro) {
                    enclavi++;
                    if (esempiEnclavi.size() < 20)
                        esempiEnclavi << QString("%1 %2 dentro %3").arg(locatore(lon, lat), t.gruppi[0][s].nome, t.gruppi[0][altro].nome);
                }
            }
        }
        out << "  celle isolate (piccole isole): " << isolate << Qt::endl;
        out << "  celle di uno stato circondate da un altro stato: " << enclavi << Qt::endl;
        for (const QString &e : esempiEnclavi)
            out << "    " << e << Qt::endl;
    }

    // ------------------------------------------------------- ricolorazione
    // Grafo dei gruppi confinanti a ogni livello (sotto lo stato: solo dentro lo stesso stato),
    // poi colorazione golosa che tiene il colore attuale quando non crea conflitti.
    for (int l = 0; l < 4; l++) {
        const int nGruppi = t.gruppi[l].size();
        std::vector<std::vector<qint32>> vicini(nGruppi);
        QSet<quint64> archi;
        auto collega = [&](qint32 a, qint32 b) {
            if (!a || !b)
                return;
            const GeoTabelle::Area &aa = t.aree[a];
            const GeoTabelle::Area &ab = t.aree[b];
            const qint32 ga = aa.id[l], gb = ab.id[l];
            if (!ga || !gb || ga == gb)
                return;
            if (l > 0 && aa.id[0] != ab.id[0])
                return;
            const quint64 k = (quint64(qMin(ga, gb)) << 32) | quint64(qMax(ga, gb));
            if (archi.contains(k))
                return;
            archi.insert(k);
            vicini[ga].push_back(gb);
            vicini[gb].push_back(ga);
        };
        for (int lon = 0; lon < N; lon++) {
            for (int lat = 0; lat < N; lat++) {
                const qint32 a = areaCella[size_t(lon) * N + lat];
                if (!a)
                    continue;
                collega(a, areaCella[size_t((lon + 1) % N) * N + lat]);
                if (lat + 1 < N)
                    collega(a, areaCella[size_t(lon) * N + lat + 1]);
            }
        }

        const int minColore = l == 0 ? 1 : 0;
        const int maxColore = l == 0 ? 6 : 9;

        int conflittiPrima = 0;
        for (quint64 k : archi) {
            if (t.gruppi[l][int(k >> 32)].colore == t.gruppi[l][int(k & 0xffffffff)].colore)
                conflittiPrima++;
        }

        std::vector<qint32> ordine;
        for (qint32 g = 1; g < nGruppi; g++)
            ordine.push_back(g);
        std::stable_sort(ordine.begin(), ordine.end(), [&](qint32 a, qint32 b) {
            return vicini[a].size() > vicini[b].size();
        });

        std::vector<bool> fatto(nGruppi, false);
        int cambiati = 0;
        for (qint32 g : ordine) {
            int usati[16] = {0};
            for (qint32 v : vicini[g]) {
                if (fatto[v])
                    usati[t.gruppi[l][v].colore]++;
            }
            int c = t.gruppi[l][g].colore;
            if (c < minColore || c > maxColore || usati[c]) {
                int scelto = -1;
                for (int k = minColore; k <= maxColore; k++) {
                    if (!usati[k]) { scelto = k; break; }
                }
                if (scelto < 0) { // tutti i colori usati dai vicini: il meno usato
                    scelto = minColore;
                    for (int k = minColore; k <= maxColore; k++) {
                        if (usati[k] < usati[scelto])
                            scelto = k;
                    }
                }
                if (scelto != c)
                    cambiati++;
                t.gruppi[l][g].colore = static_cast<quint8>(scelto);
            }
            fatto[g] = true;
        }

        int conflittiDopo = 0;
        for (quint64 k : archi) {
            if (t.gruppi[l][int(k >> 32)].colore == t.gruppi[l][int(k & 0xffffffff)].colore)
                conflittiDopo++;
        }
        out << "  colori " << nomiLivello[l] << ": " << archi.size() << " confini, stesso colore prima "
            << conflittiPrima << ", dopo " << conflittiDopo << " (" << cambiati << " gruppi ricolorati)" << Qt::endl;
    }
    out << "Analisi completata in " << tempo() << Qt::endl;

    // ------------------------------------------------------------ scrittura
    QSqlDatabase nuovo = QSqlDatabase::addDatabase("QSQLITE", nomeNuovo);
    nuovo.setDatabaseName(destinazione);
    if (!nuovo.open())
        esci(nuovo.lastError().text());

    QSqlQuery q(nuovo);
    esegui(q, "PRAGMA page_size = 4096");
    esegui(q, "PRAGMA journal_mode = OFF");
    esegui(q, "PRAGMA synchronous = OFF");
    esegui(q, "BEGIN");
    for (const QString &sql : GeoDB::schemaSql())
        esegui(q, sql);

    q.prepare("INSERT INTO info (chiave, valore) VALUES (?, ?)");
    const QList<QPair<QString, QString>> info = {
        {"versione", QString::number(GeoDB::VersioneSchema)},
        {"convertito_da", QFileInfo(origine).fileName()},
        {"data_conversione", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
    };
    for (const auto &kv : info) {
        q.bindValue(0, kv.first);
        q.bindValue(1, kv.second);
        if (!q.exec())
            esci(q.lastError().text());
    }

    const char *genitori[3] = {"stato", "regione", "provincia"};
    for (int l = 0; l < 4; l++) {
        QString colonne = "id, nome, colore, lon_min, lon_max, lat_min, lat_max";
        QString valori = "?, ?, ?, ?, ?, ?, ?";
        for (int p = 0; p < l; p++) {
            colonne += QString(", %1").arg(genitori[p]);
            valori += ", ?";
        }
        if (!q.prepare(QString("INSERT INTO %1 (%2) VALUES (%3)").arg(GeoDB::tabellaLivello(l), colonne, valori)))
            esci(q.lastError().text());
        for (int g = 1; g < t.gruppi[l].size(); g++) {
            const GeoTabelle::Gruppo &gr = t.gruppi[l][g];
            q.bindValue(0, g);
            q.bindValue(1, gr.nome);
            q.bindValue(2, gr.colore);
            q.bindValue(3, gr.lonMin);
            q.bindValue(4, gr.lonMax);
            q.bindValue(5, gr.latMin);
            q.bindValue(6, gr.latMax);
            for (int p = 0; p < l; p++)
                q.bindValue(7 + p, gr.genitore[p] ? QVariant(gr.genitore[p]) : QVariant(QMetaType::fromType<int>()));
            if (!q.exec())
                esci(q.lastError().text());
        }
    }

    if (!q.prepare("INSERT INTO aree (id, stato, regione, provincia, comune) VALUES (?, ?, ?, ?, ?)"))
        esci(q.lastError().text());
    for (int a = 1; a < t.aree.size(); a++) {
        q.bindValue(0, a);
        for (int l = 0; l < 4; l++) {
            const qint32 g = t.aree[a].id[l];
            q.bindValue(1 + l, g ? QVariant(g) : QVariant(QMetaType::fromType<int>()));
        }
        if (!q.exec())
            esci(q.lastError().text());
    }

    if (!q.prepare("INSERT INTO locatori (id, area, altezza) VALUES (?, ?, ?)"))
        esci(q.lastError().text());
    for (size_t id = 0; id < areaCella.size(); id++) {
        if (!areaCella[id])
            continue;
        q.bindValue(0, qint64(id));
        q.bindValue(1, areaCella[id]);
        q.bindValue(2, altezzaCella[id] == AltezzaNulla ? QVariant(QMetaType::fromType<int>()) : QVariant(int(altezzaCella[id])));
        if (!q.exec())
            esci(q.lastError().text());
    }
    esegui(q, "COMMIT");
    esegui(q, "PRAGMA journal_mode = DELETE");
    esegui(q, "VACUUM");
    esegui(q, "PRAGMA integrity_check");
    q.next();
    const QString integrita = q.value(0).toString();
    q.finish();
    q = QSqlQuery();
    nuovo.close();
    vecchio = QSqlDatabase();
    nuovo = QSqlDatabase();

    out << "Scritto " << destinazione << " (" << QFileInfo(destinazione).size() / (1024 * 1024) << " MB), integrità: "
        << integrita << ", tempo totale " << tempo() << Qt::endl;
    if (integrita != QLatin1String("ok"))
        esci("controllo di integrità fallito: " + integrita);
}

} // namespace

bool GeoConversione::converti(const QString &origine, const QString &destinazione, QTextStream &log, QString *errore) {
    // Si scrive su un file temporaneo e lo si rinomina solo a conversione riuscita:
    // un'interruzione non lascia mai un locatori.db a metà.
    const QString temporaneo = destinazione + QStringLiteral(".conversione");
    QFile::remove(temporaneo);
    try {
        convertiInterno(origine, temporaneo, log);
    } catch (const ErroreConversione &e) {
        QFile::remove(temporaneo);
        log << "ERRORE: " << e.messaggio << Qt::endl;
        if (errore)
            *errore = e.messaggio;
        return false;
    }
    if (QFile::exists(destinazione) || !QFile::rename(temporaneo, destinazione)) {
        QFile::remove(temporaneo);
        if (errore)
            *errore = QStringLiteral("impossibile creare %1").arg(destinazione);
        return false;
    }
    return true;
}
