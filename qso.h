#ifndef QSO_H
#define QSO_H

#include <QString>
#include <QList>
#include <QVector>
#include <QMap>
#include <QDateTime>
#include <QDebug>

#include "databasemanager.h"
#include "edi.h"
#include "linee.h"

class Qso : public QObject
{
    Q_OBJECT

public:
    struct NominativoNome {
        QString nominativo;
        QString operatore;
    };

    struct AltriParametri {
        QString nome;
        QString valore;
    };

    Qso(DatabaseManager *db, int log, int id = 0);
    bool operator==(const Qso &q) const;
    bool operator<(const Qso &q) const;
    bool operator>(const Qso &q) const;

    void insertAggiornaDB();
    void eliminaDB();
    void insertDaAdif(const QMap<QString, QString> &contatto);
    void insertDaEdi(const QMap<QString, QString> &header, const EdiRecord &record);
    Linee getLinea() const;

    double getBandaMt() const;
    static double bandaMt(double frequenzaMHz);
    // Chiave per i duplicati: stesso nominativo, stessa banda, stesso modo.
    static QString chiaveDuplicato(const QString &nominativo, double frequenzaMHz, const QString &modo);
    static double getFrequenza(double banda);

    static QVector<int> getListaQso(DatabaseManager *db, int log);
    static void sort(QList<Qso*> & qsoList);

    QList<NominativoNome> nominativoTx;
    QString locatoreTx;
    QString progressivoRx;
    QString radioTx;
    int potenzaTx;
    QString trasmissioneTx;

    QString nominativoRx;
    QString operatoreRx;
    QString locatoreRx;
    double segnaleRx;
    double frequenzaRx;
    QDateTime orarioRx;
    bool qsl;
    bool duplicato;

    QVector<AltriParametri> altro;

private:
    DatabaseManager *RFLog;
    int logId;
    int mioId;

    static const std::map<double, double> bandaToFreq;
};

#endif // QSO_H
