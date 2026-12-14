#include "geodb.h"

#include <QFileInfo>
#include <QSet>
#include <algorithm>
#include <functional>

#include "coordinate.h"

namespace {
const char *const nomiTabelle[4] = {"stati", "regioni", "province", "comuni"};
const char *const colonneGenitori[3] = {"stato", "regione", "provincia"};

QString nomeOVuoto(const QStringList &nomi, int i) {
    return i < nomi.size() ? nomi.at(i).trimmed() : QString();
}
}

// ---------------------------------------------------------------- GeoTabelle

QString GeoTabelle::chiaveGruppo(int livello, const qint32 genitori[3], const QString &nome) {
    QString k = QString::number(livello);
    for (int i = 0; i < livello; i++) {
        k += QLatin1Char('|');
        k += QString::number(genitori[i]);
    }
    k += QLatin1Char('|');
    k += nome;
    return k;
}

QString GeoTabelle::chiaveArea(const Area &a) {
    return QStringLiteral("%1|%2|%3|%4").arg(a.id[0]).arg(a.id[1]).arg(a.id[2]).arg(a.id[3]);
}

qint32 GeoTabelle::trovaGruppo(int livello, const QStringList &nomi) const {
    qint32 genitori[3] = {0, 0, 0};
    qint32 id = 0;
    for (int l = 0; l <= livello; l++) {
        const QString nome = nomeOVuoto(nomi, l);
        if (nome.isEmpty()) {
            if (l == livello || l == 0)
                return 0;
            continue; // livello intermedio vuoto: il genitore resta 0
        }
        id = indiceGruppi[l].value(chiaveGruppo(l, genitori, nome), 0);
        if (id == 0)
            return 0;
        if (l < 3)
            genitori[l] = id;
    }
    return id;
}

qint32 GeoTabelle::trovaArea(const Area &a) const {
    return indiceAree.value(chiaveArea(a), 0);
}

quint64 GeoTabelle::firma(qint32 area, int livello) const {
    if (area <= 0 || area >= aree.size())
        return 0;
    const Area &a = aree.at(area);
    for (int l = livello; l >= 0; l--) {
        if (a.id[l] != 0)
            return (quint64(l + 1) << 40) | quint64(a.id[l]);
    }
    return 0;
}

int GeoTabelle::variante(qint32 area, int livello) const {
    if (area <= 0 || area >= aree.size())
        return -1;
    const Area &a = aree.at(area);
    for (int l = livello; l >= 1; l--) {
        if (a.id[l] != 0)
            return gruppi[l].at(a.id[l]).colore;
    }
    return -1;
}

// --------------------------------------------------------------------- GeoDB

GeoDB::GeoDB(const QString &percorso, QObject *parent)
    : QObject(parent), m_db(nullptr) {
    if (!QFileInfo::exists(percorso)) {
        m_errore = tr("Database dei locatori non trovato: %1").arg(percorso);
        m_tab = std::make_shared<GeoTabelle>();
        return;
    }
    m_db = new DatabaseManager(percorso, this);
    caricaTabelle();
}

bool GeoDB::valido() const {
    return m_errore.isEmpty();
}

QString GeoDB::errore() const {
    return m_errore;
}

DatabaseManager *GeoDB::database() const {
    return m_db;
}

std::shared_ptr<const GeoTabelle> GeoDB::tabelle() const {
    QMutexLocker lock(&m_mutex);
    return m_tab;
}

const char *GeoDB::tabellaLivello(int livello) {
    return nomiTabelle[livello];
}

QStringList GeoDB::schemaSql() {
    QStringList sql;
    sql << "CREATE TABLE info (chiave TEXT PRIMARY KEY, valore TEXT)";
    const char *riquadro = "lon_min INTEGER, lon_max INTEGER, lat_min INTEGER, lat_max INTEGER";
    sql << QString("CREATE TABLE stati (id INTEGER PRIMARY KEY, nome TEXT NOT NULL UNIQUE, "
                   "colore INTEGER NOT NULL DEFAULT 0, %1)").arg(riquadro);
    sql << QString("CREATE TABLE regioni (id INTEGER PRIMARY KEY, stato INTEGER NOT NULL REFERENCES stati(id), "
                   "nome TEXT NOT NULL, colore INTEGER NOT NULL DEFAULT 0, %1, UNIQUE (stato, nome))").arg(riquadro);
    sql << QString("CREATE TABLE province (id INTEGER PRIMARY KEY, stato INTEGER NOT NULL REFERENCES stati(id), "
                   "regione INTEGER REFERENCES regioni(id), nome TEXT NOT NULL, colore INTEGER NOT NULL DEFAULT 0, %1, "
                   "UNIQUE (stato, regione, nome))").arg(riquadro);
    sql << QString("CREATE TABLE comuni (id INTEGER PRIMARY KEY, stato INTEGER NOT NULL REFERENCES stati(id), "
                   "regione INTEGER REFERENCES regioni(id), provincia INTEGER REFERENCES province(id), "
                   "nome TEXT NOT NULL, colore INTEGER NOT NULL DEFAULT 0, %1, "
                   "UNIQUE (stato, regione, provincia, nome))").arg(riquadro);
    sql << "CREATE TABLE aree (id INTEGER PRIMARY KEY, stato INTEGER NOT NULL REFERENCES stati(id), "
           "regione INTEGER REFERENCES regioni(id), provincia INTEGER REFERENCES province(id), "
           "comune INTEGER REFERENCES comuni(id))";
    // id = indiceLongitudine * 4320 + indiceLatitudine; altezza in metri (NULL se sconosciuta)
    sql << "CREATE TABLE locatori (id INTEGER PRIMARY KEY, area INTEGER NOT NULL REFERENCES aree(id), altezza INTEGER)";
    return sql;
}

bool GeoDB::caricaTabelle() {
    auto t = std::make_shared<GeoTabelle>();

    std::unique_ptr<QSqlQuery> q(m_db->getQueryBind());
    q->setForwardOnly(true);

    if (!q->exec("SELECT valore FROM info WHERE chiave = 'versione'") || !q->next()
        || q->value(0).toInt() != VersioneSchema) {
        m_errore = tr("Il database dei locatori non è nel formato atteso (versione %1). "
                      "Convertilo con lo strumento convertidb.").arg(VersioneSchema);
        QMutexLocker lock(&m_mutex);
        m_tab = t;
        return false;
    }

    for (int livello = 0; livello < 4; livello++) {
        QString sql = "SELECT id, nome, colore, lon_min, lon_max, lat_min, lat_max";
        for (int g = 0; g < livello; g++)
            sql += QString(", IFNULL(%1, 0)").arg(colonneGenitori[g]);
        sql += QString(" FROM %1 ORDER BY id").arg(nomiTabelle[livello]);

        if (!q->exec(sql)) {
            m_errore = q->lastError().text();
            return false;
        }

        QVector<GeoTabelle::Gruppo> &v = t->gruppi[livello];
        v.resize(1);
        while (q->next()) {
            const int id = q->value(0).toInt();
            if (id >= v.size())
                v.resize(id + 1);
            GeoTabelle::Gruppo &g = v[id];
            g.nome = q->value(1).toString();
            g.colore = static_cast<quint8>(q->value(2).toInt());
            if (!q->value(3).isNull()) {
                g.lonMin = q->value(3).toInt();
                g.lonMax = q->value(4).toInt();
                g.latMin = q->value(5).toInt();
                g.latMax = q->value(6).toInt();
            }
            for (int p = 0; p < livello; p++)
                g.genitore[p] = q->value(7 + p).toInt();
            t->indiceGruppi[livello].insert(GeoTabelle::chiaveGruppo(livello, g.genitore, g.nome), id);
        }
    }

    if (!q->exec("SELECT id, stato, IFNULL(regione, 0), IFNULL(provincia, 0), IFNULL(comune, 0) FROM aree ORDER BY id")) {
        m_errore = q->lastError().text();
        return false;
    }
    t->aree.resize(1);
    while (q->next()) {
        const int id = q->value(0).toInt();
        if (id >= t->aree.size())
            t->aree.resize(id + 1);
        GeoTabelle::Area &a = t->aree[id];
        for (int l = 0; l < 4; l++)
            a.id[l] = q->value(1 + l).toInt();
        t->indiceAree.insert(GeoTabelle::chiaveArea(a), id);
    }

    QMutexLocker lock(&m_mutex);
    m_tab = t;
    return true;
}

int GeoDB::idCella(const QString &locatore) {
    if (!Coordinate::validaLocatore(locatore) || locatore.size() != 6)
        return -1;
    int lon, lat;
    Coordinate::toRowCol(locatore.toUpper(), lon, lat); // "row" = longitudine, "col" = latitudine
    if (lon < 0 || lon >= Lato || lat < 0 || lat >= Lato)
        return -1;
    return lon * Lato + lat;
}

QString GeoDB::locatoreCella(int id) {
    return Coordinate::fromRowCol(id / Lato, id % Lato);
}

namespace {
QStringList nomiOrdinati(const QVector<GeoTabelle::Gruppo> &v, const std::function<bool(const GeoTabelle::Gruppo &)> &filtro) {
    QStringList r;
    for (int i = 1; i < v.size(); i++) {
        if (!v[i].nome.isEmpty() && filtro(v[i]))
            r << v[i].nome;
    }
    std::sort(r.begin(), r.end(), [](const QString &a, const QString &b) {
        return QString::localeAwareCompare(a, b) < 0;
    });
    r.removeDuplicates();
    return r;
}
}

QStringList GeoDB::stati() const {
    auto t = tabelle();
    return nomiOrdinati(t->gruppi[0], [](const GeoTabelle::Gruppo &) { return true; });
}

QStringList GeoDB::regioni(const QString &stato) const {
    auto t = tabelle();
    const qint32 s = t->trovaGruppo(0, {stato});
    if (!s)
        return {};
    return nomiOrdinati(t->gruppi[1], [s](const GeoTabelle::Gruppo &g) { return g.genitore[0] == s; });
}

QStringList GeoDB::province(const QString &stato, const QString &regione) const {
    auto t = tabelle();
    const qint32 s = t->trovaGruppo(0, {stato});
    const qint32 r = regione.trimmed().isEmpty() ? 0 : t->trovaGruppo(1, {stato, regione});
    if (!s || (!r && !regione.trimmed().isEmpty()))
        return {};
    return nomiOrdinati(t->gruppi[2], [s, r](const GeoTabelle::Gruppo &g) {
        return g.genitore[0] == s && g.genitore[1] == r;
    });
}

QStringList GeoDB::comuni(const QString &stato, const QString &regione, const QString &provincia) const {
    auto t = tabelle();
    const qint32 s = t->trovaGruppo(0, {stato});
    const qint32 r = regione.trimmed().isEmpty() ? 0 : t->trovaGruppo(1, {stato, regione});
    const qint32 p = provincia.trimmed().isEmpty() ? 0 : t->trovaGruppo(2, {stato, regione, provincia});
    if (!s)
        return {};
    return nomiOrdinati(t->gruppi[3], [s, r, p](const GeoTabelle::Gruppo &g) {
        return g.genitore[0] == s && g.genitore[1] == r && g.genitore[2] == p;
    });
}

QStringList GeoDB::locatoriDi(const QStringList &nomi) const {
    auto t = tabelle();
    int livello = -1;
    for (int l = 0; l < 4; l++) {
        if (!nomeOVuoto(nomi, l).isEmpty())
            livello = l;
    }
    if (livello < 0 || !m_db)
        return {};

    const qint32 id = t->trovaGruppo(livello, nomi);
    if (!id)
        return {};
    const GeoTabelle::Gruppo &g = t->gruppi[livello].at(id);
    if (g.lonMin > g.lonMax)
        return {};

    // Le aree che stanno dentro il gruppo cercato.
    QSet<qint32> areeOk;
    for (int a = 1; a < t->aree.size(); a++) {
        if (t->aree[a].id[livello] == id)
            areeOk.insert(a);
    }

    QStringList r;
    std::unique_ptr<QSqlQuery> q(m_db->getQueryBind());
    q->setForwardOnly(true);
    q->prepare("SELECT id, area FROM locatori WHERE id BETWEEN ? AND ?");
    for (int lon = g.lonMin; lon <= g.lonMax; lon++) {
        q->bindValue(0, lon * Lato + g.latMin);
        q->bindValue(1, lon * Lato + g.latMax);
        if (!q->exec())
            break;
        while (q->next()) {
            if (areeOk.contains(q->value(1).toInt()))
                r << locatoreCella(q->value(0).toInt());
        }
    }
    r.sort();
    return r;
}

GeoDB::Info GeoDB::info(const QString &locatore) const {
    Info info;
    const int id = idCella(locatore);
    if (id < 0 || !m_db)
        return info;

    std::unique_ptr<QSqlQuery> q(m_db->getQueryBind());
    q->setForwardOnly(true);
    q->prepare("SELECT area, altezza FROM locatori WHERE id = ?");
    q->bindValue(0, id);
    if (!q->exec() || !q->next())
        return info;

    auto t = tabelle();
    const qint32 area = q->value(0).toInt();
    if (area <= 0 || area >= t->aree.size())
        return info;

    info.presente = true;
    for (int l = 0; l < 4; l++) {
        const qint32 g = t->aree[area].id[l];
        if (g)
            info.nomi[l] = t->gruppi[l].at(g).nome;
    }
    info.altezzaValida = !q->value(1).isNull();
    info.altezza = q->value(1).toInt();
    return info;
}

bool GeoDB::riquadro(const QStringList &nomi, QString &da, QString &a) const {
    auto t = tabelle();
    int livello = -1;
    for (int l = 0; l < 4; l++) {
        if (!nomeOVuoto(nomi, l).isEmpty())
            livello = l;
    }
    if (livello < 0)
        return false;
    const qint32 id = t->trovaGruppo(livello, nomi);
    if (!id)
        return false;
    const GeoTabelle::Gruppo &g = t->gruppi[livello].at(id);
    if (g.lonMin > g.lonMax)
        return false;
    da = Coordinate::fromRowCol(g.lonMin, g.latMin);
    a = Coordinate::fromRowCol(g.lonMax, g.latMax);
    return true;
}

int GeoDB::colore(const QStringList &nomi) const {
    auto t = tabelle();
    const int livello = nomi.size() - 1;
    if (livello < 0 || livello > 3)
        return -1;
    const qint32 id = t->trovaGruppo(livello, nomi);
    return id ? t->gruppi[livello].at(id).colore : -1;
}

bool GeoDB::setColore(const QStringList &nomi, int colore) {
    if (!m_db)
        return false;
    const int livello = nomi.size() - 1;
    if (livello < 0 || livello > 3)
        return false;

    auto vecchie = tabelle();
    const qint32 id = vecchie->trovaGruppo(livello, nomi);
    if (!id)
        return false;

    std::unique_ptr<QSqlQuery> q(m_db->getQueryBind());
    q->prepare(QString("UPDATE %1 SET colore = ? WHERE id = ?").arg(nomiTabelle[livello]));
    q->bindValue(0, colore);
    q->bindValue(1, id);
    if (!q->exec()) {
        qWarning() << "Errore salvataggio colore:" << q->lastError().text();
        return false;
    }

    auto nuove = std::make_shared<GeoTabelle>(*vecchie);
    nuove->gruppi[livello][id].colore = static_cast<quint8>(colore);
    QMutexLocker lock(&m_mutex);
    m_tab = nuove;
    return true;
}

quint8 GeoDB::coloreLibero(const GeoTabelle &t, int livello, int cella, qint32 escludi) const {
    // Colore per un gruppo nuovo, diverso da quelli dei gruppi vicini allo stesso livello.
    const int maxColore = livello == 0 ? 6 : 9;
    const int minColore = livello == 0 ? 1 : 0;
    QSet<int> usati;

    std::unique_ptr<QSqlQuery> q(m_db->getQueryBind());
    q->setForwardOnly(true);
    q->prepare("SELECT area FROM locatori WHERE id IN (?, ?, ?, ?)");
    const int lon = cella / Lato, lat = cella % Lato;
    q->bindValue(0, ((lon + Lato - 1) % Lato) * Lato + lat);
    q->bindValue(1, ((lon + 1) % Lato) * Lato + lat);
    q->bindValue(2, lon * Lato + qMax(0, lat - 1));
    q->bindValue(3, lon * Lato + qMin(Lato - 1, lat + 1));
    if (q->exec()) {
        while (q->next()) {
            const qint32 a = q->value(0).toInt();
            if (a > 0 && a < t.aree.size()) {
                const qint32 g = t.aree[a].id[livello];
                if (g && g != escludi)
                    usati.insert(t.gruppi[livello].at(g).colore);
            }
        }
    }
    for (int c = minColore; c <= maxColore; c++) {
        if (!usati.contains(c))
            return static_cast<quint8>(c);
    }
    return static_cast<quint8>(minColore);
}

qint32 GeoDB::creaGruppo(GeoTabelle &t, int livello, const qint32 genitori[3], const QString &nome, int lon, int lat) {
    std::unique_ptr<QSqlQuery> q(m_db->getQueryBind());
    QString colonne = "nome, colore, lon_min, lon_max, lat_min, lat_max";
    QString valori = "?, ?, ?, ?, ?, ?";
    for (int g = 0; g < livello; g++) {
        colonne += QString(", %1").arg(colonneGenitori[g]);
        valori += ", ?";
    }
    q->prepare(QString("INSERT INTO %1 (%2) VALUES (%3)").arg(nomiTabelle[livello], colonne, valori));
    const quint8 colore = coloreLibero(t, livello, lon * Lato + lat, 0);
    q->bindValue(0, nome);
    q->bindValue(1, colore);
    q->bindValue(2, lon);
    q->bindValue(3, lon);
    q->bindValue(4, lat);
    q->bindValue(5, lat);
    for (int g = 0; g < livello; g++)
        q->bindValue(6 + g, genitori[g] ? QVariant(genitori[g]) : QVariant(QMetaType::fromType<int>()));
    if (!q->exec()) {
        qWarning() << "Errore creazione gruppo:" << q->lastError().text();
        return 0;
    }

    const qint32 id = q->lastInsertId().toInt();
    if (id >= t.gruppi[livello].size())
        t.gruppi[livello].resize(id + 1);
    GeoTabelle::Gruppo &gr = t.gruppi[livello][id];
    gr.nome = nome;
    gr.colore = colore;
    for (int g = 0; g < livello; g++)
        gr.genitore[g] = genitori[g];
    gr.allarga(lon, lat);
    t.indiceGruppi[livello].insert(GeoTabelle::chiaveGruppo(livello, genitori, nome), id);
    return id;
}

bool GeoDB::salvaCella(const QString &locatore, const QStringList &nomi, bool altezzaValida, int altezza) {
    const int cella = idCella(locatore);
    if (cella < 0 || !m_db)
        return false;

    const int lon = cella / Lato, lat = cella % Lato;
    auto nuove = std::make_shared<GeoTabelle>(*tabelle());

    m_db->transactionBegin();
    std::unique_ptr<QSqlQuery> q(m_db->getQueryBind());

    if (nomeOVuoto(nomi, 0).isEmpty()) {
        q->prepare("DELETE FROM locatori WHERE id = ?");
        q->bindValue(0, cella);
        const bool ok = q->exec();
        if (ok)
            m_db->transactionCommit();
        else
            m_db->transactionRollback();
        return ok;
    }

    // Trova o crea i gruppi livello per livello.
    GeoTabelle::Area area;
    qint32 genitori[3] = {0, 0, 0};
    for (int l = 0; l < 4; l++) {
        const QString nome = nomeOVuoto(nomi, l);
        if (nome.isEmpty())
            continue;
        qint32 id = nuove->indiceGruppi[l].value(GeoTabelle::chiaveGruppo(l, genitori, nome), 0);
        if (!id) {
            id = creaGruppo(*nuove, l, genitori, nome, lon, lat);
            if (!id) {
                m_db->transactionRollback();
                return false;
            }
        } else {
            GeoTabelle::Gruppo &g = nuove->gruppi[l][id];
            if (lon < g.lonMin || lon > g.lonMax || lat < g.latMin || lat > g.latMax) {
                g.allarga(lon, lat);
                q->prepare(QString("UPDATE %1 SET lon_min = ?, lon_max = ?, lat_min = ?, lat_max = ? WHERE id = ?").arg(nomiTabelle[l]));
                q->bindValue(0, g.lonMin);
                q->bindValue(1, g.lonMax);
                q->bindValue(2, g.latMin);
                q->bindValue(3, g.latMax);
                q->bindValue(4, id);
                q->exec();
            }
        }
        area.id[l] = id;
        if (l < 3)
            genitori[l] = id;
    }

    qint32 idArea = nuove->trovaArea(area);
    if (!idArea) {
        q->prepare("INSERT INTO aree (stato, regione, provincia, comune) VALUES (?, ?, ?, ?)");
        for (int l = 0; l < 4; l++)
            q->bindValue(l, area.id[l] ? QVariant(area.id[l]) : QVariant(QMetaType::fromType<int>()));
        if (!q->exec()) {
            qWarning() << "Errore creazione area:" << q->lastError().text();
            m_db->transactionRollback();
            return false;
        }
        idArea = q->lastInsertId().toInt();
        if (idArea >= nuove->aree.size())
            nuove->aree.resize(idArea + 1);
        nuove->aree[idArea] = area;
        nuove->indiceAree.insert(GeoTabelle::chiaveArea(area), idArea);
    }

    q->prepare("INSERT INTO locatori (id, area, altezza) VALUES (?, ?, ?) "
               "ON CONFLICT(id) DO UPDATE SET area = excluded.area, altezza = excluded.altezza");
    q->bindValue(0, cella);
    q->bindValue(1, idArea);
    q->bindValue(2, altezzaValida ? QVariant(altezza) : QVariant(QMetaType::fromType<int>()));
    if (!q->exec()) {
        qWarning() << "Errore salvataggio cella:" << q->lastError().text();
        m_db->transactionRollback();
        return false;
    }

    m_db->transactionCommit();
    QMutexLocker lock(&m_mutex);
    m_tab = nuove;
    return true;
}
