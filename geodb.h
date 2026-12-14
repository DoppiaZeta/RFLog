#ifndef GEODB_H
#define GEODB_H

#include <QObject>
#include <QHash>
#include <QMutex>
#include <QStringList>
#include <QVector>
#include <memory>

#include "databasemanager.h"

// Struttura del database dei locatori (locatori.db, versione 2).
//
// Ogni cella del reticolo 4320 x 4320 (i sottoquadrati del locatore a 6 caratteri,
// 1/12° di longitudine x 1/24° di latitudine) ha come id
//     id = indiceLongitudine * 4320 + indiceLatitudine
// così una colonna della mappa è un intervallo contiguo di id e si legge
// direttamente dalla chiave primaria, senza indici aggiuntivi.
//
// Le celle puntano a un'"area" (combinazione stato/regione/provincia/comune);
// i nomi e i colori stanno una volta sola nelle tabelle stati, regioni,
// province e comuni. Latitudine e longitudine non sono salvate: si ricavano
// dal locatore.
//
// Un gruppo è identificato dai suoi genitori più il nome: due province con lo
// stesso nome in regioni diverse sono gruppi diversi. Un livello mancante
// (ad es. nessun comune) è 0.

struct GeoTabelle {
    enum Livello { Stato = 0, Regione = 1, Provincia = 2, Comune = 3 };

    struct Gruppo {
        QString nome;
        qint32 genitore[3] = {0, 0, 0}; // id di stato, regione, provincia (solo quelli dei livelli superiori)
        quint8 colore = 0;
        // Riquadro occupato, in indici di cella; lonMin > lonMax significa vuoto
        qint32 lonMin = 1 << 30, lonMax = -1, latMin = 1 << 30, latMax = -1;

        void allarga(int lon, int lat) {
            lonMin = qMin(lonMin, lon); lonMax = qMax(lonMax, lon);
            latMin = qMin(latMin, lat); latMax = qMax(latMax, lat);
        }
    };

    struct Area {
        qint32 id[4] = {0, 0, 0, 0}; // stato, regione, provincia, comune
    };

    QVector<Gruppo> gruppi[4]; // l'indice è l'id; l'elemento 0 non è usato
    QVector<Area> aree;        // l'indice è l'id; l'elemento 0 non è usato
    QHash<QString, qint32> indiceGruppi[4];
    QHash<QString, qint32> indiceAree;

    static QString chiaveGruppo(int livello, const qint32 genitori[3], const QString &nome);
    static QString chiaveArea(const Area &a);

    // Trova l'id di un gruppo dati i nomi dei livelli 0..livello (vuoto = mancante). 0 se non esiste.
    qint32 trovaGruppo(int livello, const QStringList &nomi) const;
    qint32 trovaArea(const Area &a) const;

    // Firma del gruppo di un'area a un certo livello: due aree con la stessa firma
    // appartengono allo stesso gruppo a quel livello (anche se il livello è vuoto).
    quint64 firma(qint32 area, int livello) const;

    // Colore del gruppo a un livello per la mappa politica, risalendo fino alla regione
    // se il livello è vuoto. -1 se non c'è nessun livello sotto lo stato.
    int variante(qint32 area, int livello) const;
};

class GeoDB : public QObject
{
    Q_OBJECT
public:
    static constexpr int Lato = 4320;
    static constexpr int VersioneSchema = 2;

    explicit GeoDB(const QString &percorso, QObject *parent = nullptr);

    bool valido() const;
    QString errore() const;
    DatabaseManager *database() const;

    // Istantanea immutabile delle tabelle: si può usare da qualsiasi thread.
    std::shared_ptr<const GeoTabelle> tabelle() const;

    static int idCella(const QString &locatore);  // -1 se non valido
    static QString locatoreCella(int id);
    static int lonCella(int id) { return id / Lato; }
    static int latCella(int id) { return id % Lato; }

    QStringList stati() const;
    QStringList regioni(const QString &stato) const;
    QStringList province(const QString &stato, const QString &regione) const;
    QStringList comuni(const QString &stato, const QString &regione, const QString &provincia) const;
    QStringList locatoriDi(const QStringList &nomi) const;

    struct Info {
        bool presente = false;
        QString nomi[4];
        bool altezzaValida = false;
        int altezza = 0;
    };
    Info info(const QString &locatore) const;

    // Riquadro di un gruppo (nomi dei livelli 0..n) come coppia di locatori.
    bool riquadro(const QStringList &nomi, QString &da, QString &a) const;

    int colore(const QStringList &nomi) const; // -1 se il gruppo non esiste
    bool setColore(const QStringList &nomi, int colore);

    // Inserisce o aggiorna una cella. Con stato vuoto la cella viene tolta (mare).
    bool salvaCella(const QString &locatore, const QStringList &nomi, bool altezzaValida, int altezza);

    // Schema del database: usato anche dallo strumento di conversione.
    static QStringList schemaSql();
    static const char *tabellaLivello(int livello);

private:
    bool caricaTabelle();
    qint32 creaGruppo(GeoTabelle &t, int livello, const qint32 genitori[3], const QString &nome, int lon, int lat);
    quint8 coloreLibero(const GeoTabelle &t, int livello, int cella, qint32 escludi) const;

    DatabaseManager *m_db;
    QString m_errore;
    mutable QMutex m_mutex;
    std::shared_ptr<const GeoTabelle> m_tab;
};

#endif // GEODB_H
