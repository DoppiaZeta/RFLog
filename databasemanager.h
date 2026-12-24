#ifndef DATABASEMANAGER_H
#define DATABASEMANAGER_H

#include <QObject>
#include <QtSql/QSqlDatabase>
#include <QtSql/QSqlQuery>
#include <QtSql/QSqlError>
#include <QtSql/QSqlRecord>
#include <QString>
#include <QVector>
#include <QMutex>
#include <QPointer>
#include <QThread>
#include <QtConcurrent/QtConcurrent>
#include <QDebug>

class DBResult {
public:
    DBResult();
    bool isEmpty() const;
    bool hasRows() const;
    int getRigheCount() const;
    int size() const;
    int count() const;

    QString getCella(const int & riga, const QString &colonna);
    QString getCella(const QString &colonna); // monoriga

    QString getCella(const int & riga, const int & colonna);
    QString getCella(const int & colonna); // monoriga

    QVector<QString> colonne;
    QVector<QVector<QString>> tabella;
    bool successo;
    QString errore;     // il testo dell'errore, se successo è false
};

class DatabaseManager : public QObject
{
    Q_OBJECT
public:
    explicit DatabaseManager(const QString &databasePath, QObject *parent = nullptr);
    explicit DatabaseManager(const DatabaseManager *otherManager, QObject *parent = nullptr);
    ~DatabaseManager();

    QSqlQuery * getQueryBind();
    DBResult* executeQuery(const QString &queryStr);
    DBResult* executeQuery(QSqlQuery *query);
    void executeQueryNoRes(const QString &queryStr);
    void executeQueryNoRes(QSqlQuery *query);
    // L'ultimo errore di questo thread ("" se l'ultima query è riuscita).
    QString lastError();

    static QString escape(const QString &txt);

    void releaseConnection();
    void cleanUpConnections();

    void transactionBegin();
    void transactionCommit();
    void transactionRollback();

private:
    QSqlDatabase getConnection();
    QString getConnectionName();
    DBResult* fallita(DBResult *ret, const QString &errore, const QString &queryStr);

    QString m_databasePath;
    bool m_scrittura;       // vale per tutte le connessioni, in ogni thread e anche se si riaprono

    QMutex mutex;
    // QPointer: diventa nullo da solo quando il thread viene distrutto,
    // così cleanUpConnections() non tocca mai un thread già cancellato.
    QMap<QString, QPointer<QThread>> activeConnections;
    QMap<QString, QString> m_errori;    // connessione (cioè thread) -> ultimo errore

    static int m_int_static;
    int m_int;
};

#endif // DATABASEMANAGER_H
