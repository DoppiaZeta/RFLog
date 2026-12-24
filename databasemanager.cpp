#include "databasemanager.h"

int DatabaseManager::m_int_static = 0;

DatabaseManager::DatabaseManager(const QString &databasePath, QObject *parent)
    : QObject(parent), m_databasePath(databasePath), m_scrittura(true), m_int(m_int_static++)
{
    getConnection();    // si apre subito, così il file nasce se non c'è
}

DatabaseManager::DatabaseManager(const DatabaseManager *otherManager, QObject *parent)
    : QObject(parent), m_databasePath(otherManager ? otherManager->m_databasePath : QString()), m_scrittura(false), m_int(m_int_static++)
{
    getConnection();
}

DatabaseManager::~DatabaseManager() {
    releaseConnection();    // quella di questo thread, che è ancora in esecuzione
    cleanUpConnections();   // quelle dei thread finiti
}

DBResult::DBResult() {
    successo = true;
}

bool DBResult::isEmpty() const {
    return tabella.size() == 0;
}

bool DBResult::hasRows() const {
    return tabella.size() > 0;
}

int DBResult::getRigheCount() const {
    return tabella.length();
}

int DBResult::size() const {
    return tabella.length();
}

int DBResult::count() const {
    return tabella.length();
}

QString DBResult::getCella(const int & riga, const QString &colonna) {
    if(tabella.size() > riga && riga >= 0) {
        int c = colonne.indexOf(colonna);
        if(c >= 0)
            return tabella[riga][c];
        qWarning() << "DBResult: la colonna" << colonna << "non c'è, ci sono" << colonne;
    }

    return QString();
}

QString DBResult::getCella(const QString &colonna) {
    return getCella(0, colonna);
}

QString DBResult::getCella(const int & riga, const int & colonna) {
    if(tabella.size() > riga && colonne.size() > colonna && riga >= 0 && colonna >= 0) {
        return tabella[riga][colonna];
    }

    return QString();
}

QString DBResult::getCella(const int & colonna) {
    return getCella(0, colonna);
}

QSqlQuery * DatabaseManager::getQueryBind() {
    return new QSqlQuery(getConnection());
}

QString DatabaseManager::escape(const QString &txt) {
    QString escaped = txt;
    escaped.replace("'", "''");  // Raddoppia i singoli apici, necessario per SQLite
    return escaped;
}

void DatabaseManager::executeQueryNoRes(const QString &queryStr) {
    delete executeQuery(queryStr);
}

void DatabaseManager::executeQueryNoRes(QSqlQuery *query) {
    delete executeQuery(query);
}

DBResult* DatabaseManager::executeQuery(const QString &queryStr) {
    // Non usare il costruttore QSqlQuery(queryStr, db): esegue già la query,
    // e il successivo exec() la eseguirebbe una seconda volta.
    QSqlQuery query(getConnection());
    query.setForwardOnly(true);
    if (!query.prepare(queryStr))       // qui l'errore dice cosa non va, dopo exec() direbbe solo "No query"
        return fallita(new DBResult, query.lastError().text(), queryStr);
    return executeQuery(&query);
}

DBResult* DatabaseManager::executeQuery(QSqlQuery *query) {
    DBResult *ret = new DBResult;

    // I risultati si leggono una volta sola dall'inizio alla fine: niente buffer per lo scorrimento all'indietro.
    if (!query->isActive())
        query->setForwardOnly(true);

    if (!query->exec())
        return fallita(ret, query->lastError().text(), query->lastQuery());

    QSqlRecord riga = query->record();
    const int numColonne = riga.count();
    ret->colonne.reserve(numColonne);
    for (int i = 0; i < numColonne; ++i) {
        ret->colonne.append(riga.fieldName(i));
    }

    while (query->next()) {
        QVector<QString> row;
        row.reserve(numColonne);
        for (int i = 0; i < numColonne; ++i) {
            row.append(query->value(i).toString());
        }
        ret->tabella.append(row);
    }

    // next() si ferma anche per un errore, non solo alla fine: le righe lette fin lì restano, ma non è riuscita
    if (query->lastError().isValid())
        return fallita(ret, query->lastError().text(), query->lastQuery());

    ret->successo = true;
    QMutexLocker locker(&mutex);
    m_errori.remove(getConnectionName());

    return ret;
}

DBResult* DatabaseManager::fallita(DBResult *ret, const QString &errore, const QString &queryStr) {
    ret->successo = false;
    ret->errore = errore;
    qWarning() << "Failed to execute query:" << errore;
    qWarning() << "Query:" << queryStr;

    QString connectionName = getConnectionName();
    if (QSqlDatabase::contains(connectionName)) {
        QSqlDatabase db = QSqlDatabase::database(connectionName, false);
        if (!db.isValid()) {
            qWarning() << "Database connection is invalid.";
        } else if (!db.isOpen()) {
            qWarning() << "Database connection is not open:" << db.lastError().text();
        }
    }
    if (!QSqlDatabase::isDriverAvailable("QSQLITE")) {
        qWarning() << "QSQLITE driver not available. Install the Qt SQLite plugin (e.g. libqt5sql5-sqlite).";
    }

    QMutexLocker locker(&mutex);
    m_errori[connectionName] = errore;
    return ret;
}

QString DatabaseManager::lastError() {
    {
        QMutexLocker locker(&mutex);
        const QString errore = m_errori.value(getConnectionName());
        if (!errore.isEmpty())
            return errore;
    }
    return getConnection().lastError().text();      // apertura e transazioni
}

QString DatabaseManager::getConnectionName() {
    return QString("Conn_%1").arg(QString::number(m_int) + "_" + QString::number((quintptr)QThread::currentThread()));
}

QSqlDatabase DatabaseManager::getConnection() {
    QMutexLocker locker(&mutex);
    QString connectionName = getConnectionName();

    if (QSqlDatabase::contains(connectionName)) {
        QSqlDatabase dbret = QSqlDatabase::database(connectionName);

        if(dbret.isOpen())
            return dbret;
        else
            activeConnections.remove(connectionName);
    }

    // Crea una nuova connessione per il thread
    QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", connectionName);
    db.setDatabaseName(m_databasePath);
    if (!m_scrittura) {
        db.setConnectOptions("QSQLITE_OPEN_READONLY");
    }
    if (!db.open()) {
        qDebug() << "Errore nell'apertura del database:" << db.lastError().text();
    }

    QSqlQuery q(db);
    q.exec("PRAGMA temp_store=MEMORY;");
    q.exec("PRAGMA foreign_keys = ON;");    // vale per la singola connessione: serve in ogni thread

    if(m_scrittura) {
        q.exec("PRAGMA journal_mode=WAL;");
        q.exec("PRAGMA synchronous=NORMAL;");
        q.exec("PRAGMA cache_size=5000;");
        q.exec("PRAGMA locking_mode=NORMAL;");
        q.exec("PRAGMA busy_timeout=5000;");
    } else {
        q.exec("PRAGMA journal_mode=OFF;");
        q.exec("PRAGMA synchronous=OFF;");
    }

    // Registra la connessione
    activeConnections[connectionName] = QThread::currentThread();

    return db;
}

void DatabaseManager::releaseConnection() {
    QMutexLocker locker(&mutex);
    QString connectionName = getConnectionName();

    if (QSqlDatabase::contains(connectionName)) {
        QSqlDatabase::removeDatabase(connectionName);
        activeConnections.remove(connectionName);
    }
    m_errori.remove(connectionName);
}

void DatabaseManager::cleanUpConnections() {
    QMutexLocker locker(&mutex);

    QList<QString> toRemove;
    for (auto it = activeConnections.begin(); it != activeConnections.end(); ++it) {
        const QPointer<QThread> &thread = it.value();
        if (thread.isNull() || !thread->isRunning()) { // thread distrutto o terminato
            toRemove.append(it.key());
        }
    }

    for (const auto &connectionName : toRemove) {
        if (QSqlDatabase::contains(connectionName)) {
            QSqlDatabase::removeDatabase(connectionName);
        }
        activeConnections.remove(connectionName);
        m_errori.remove(connectionName);
    }
}

void DatabaseManager::transactionBegin() {
    getConnection().transaction();
}

void DatabaseManager::transactionCommit() {
    getConnection().commit();
}

void DatabaseManager::transactionRollback() {
    getConnection().rollback();
}
