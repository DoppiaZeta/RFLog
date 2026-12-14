#ifndef MAPPA_H
#define MAPPA_H

#include <QPainter>
#include <QWidget>
#include <QElapsedTimer>
#include <QImage>
#include <QTimer>
#include <QVector>
#include <QPair>
#include <QMouseEvent>
#include <QMutex>
#include <QThread>
#include <QWaitCondition>
#include <memory>
#include "databasemanager.h"
#include "geodb.h"
#include "coordinate.h"
#include "linee.h"

class Mappa : public QWidget {
    Q_OBJECT

public:
    enum class tipoMappa {polica, geografica, stati, regioni, provincie, comuni};

    explicit Mappa(GeoDB *geo, QWidget *mappaConfig, QWidget *parent = nullptr);
    ~Mappa();

    // Mostra la zona da locatore_da (lato ovest) a locatore_a (lato est). Se il lato ovest
    // è più a est del lato est, la zona attraversa l'antimeridiano (es. da Asia ad America).
    void setMatrice(const QString& locatore_da, const QString& locatore_a);
    // Centra la mappa sul locatore, mezzoLato celle per parte; a est e a ovest il mondo gira.
    void centraSu(const QString &locatore, int mezzoLato);
    void addLinea(const Linee l, bool refresh = true);
    void delLinea(const Linee l);
    void delAllLinee(bool refresh = true);
    void adattaMappaLinee();
    void reload();
    void setTipoMappa(tipoMappa t, bool ricarica = true);

    QString getStato() const;
    void setStato(const QString & s);
    tipoMappa getTipo() const;

    // true se il locatore cade dentro l'area mostrata (e la mappa è caricata)
    bool contiene(const QString &locatore) const;

    // La zona mostrata ridisegnata più grande (fino a 4 volte), ricaricando i dati con
    // più dettaglio. Blocca fino alla fine; immagine vuota se non c'è niente da mostrare.
    QImage screenshotAltaRisoluzione();

signals:
    void mouseLocatore(QString locatore); // Segnale per il quadrato sotto il mouse
    void mouseLocatoreDPPCLK(QString locatore); // Segnale per il quadrato sotto il mouse
    void matriceCaricata();
    void matriceDaA(QString da, QString a);


protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    // Zona mostrata, in celle del reticolo. In longitudine il mondo gira: la colonna i
    // della vista è la longitudine (lon0 + i) % 4320. In latitudine no.
    struct Vista {
        int lon0 = 0;  // longitudine del lato ovest, 0..4319
        int nLon = 0;  // celle in larghezza, 1..4320
        int lat0 = 0;  // latitudine del lato sud
        int lat1 = 0;  // latitudine del lato nord
        bool valida() const { return nLon > 0; }
        int nLat() const { return lat1 - lat0 + 1; }
        int lonEst() const { return (lon0 + nLon - 1) % colonnePerRiga; }
    };
    static Vista vistaDaLocatori(const QString &ovest, const QString &est);
    // Longitudine (anche fuori da 0..4319) equivalente a lon e più vicina a riferimento.
    static double lonVicina(double lon, double riferimento);

    // Dati della mappa in array piatti: una cella per (riga, colonna) a schermo.
    // Le righe vanno da nord a sud, le colonne da ovest a est.
    struct DatiMappa {
        int righe = 0;
        int colonne = 0;
        bool conConfini = false; // celle filtrate sullo stato scelto (mappe stati/regioni/province/comuni)
        int dettaglio = 0;       // livello più fine distinto dai colori nella mappa politica
        int latNord = 0;         // indice di latitudine della prima riga (le righe scendono verso sud)
        int passoLat = 1;        // celle di latitudine fra una riga e la successiva

        // Istantanea di nomi e colori al momento del caricamento.
        std::shared_ptr<const GeoTabelle> tabelle;

        QVector<qint32> area;     // 0 = cella assente (mare o fuori dallo stato scelto)
        QVector<float> altezza;
        QVector<quint8> giallo;   // bit 0..3: il gruppo del livello contiene la destinazione di una linea

        int indice(int riga, int colonna) const { return riga * colonne + colonna; }
        bool presente(int idx) const { return area[idx] != 0; }
    };

    struct MatriceLoadRequest {
        Vista vista;
        int maxCelle = 250000; // celle caricate al massimo (si salta in modo uniforme)
        int maxAsse = 2000;    // celle al massimo per lato
        QString stato;
        tipoMappa tipo;
        QList<Linee> linee;
        int requestId;
    };

    struct MatriceLoadResult {
        std::shared_ptr<DatiMappa> dati;
        Vista vista;
        int requestId;
    };

    std::shared_ptr<DatiMappa> caricaMatriceDaDb(const MatriceLoadRequest &request);
    void avviaCaricamento(bool mostraClessidra);
    void adattaAspetto(Vista &v) const;
    void startLoaderThread();
    void stopLoaderThread();
    void loaderLoop();

    void costruisciCache();
    void costruisciLinee();
    // Celle e confini su un'immagine di px pixel; spessore = larghezza dei confini in pixel.
    QImage disegnaCelle(const DatiMappa &d, tipoMappa tipo, const QSize &px, int spessore);
    // Archi, stazioni e perni su dest (coordinate logiche = quelle del widget).
    void disegnaLinee(QImage &dest);
    QVector<QRgb> calcolaColori(const DatiMappa &dati, tipoMappa tipo);

    static void disegnaPerno(QPainter &painter, const QPointF &punta);
    static void disegnaStazione(QPainter &painter, const QPointF &centro);
    QColor calcolaColoreAltitudine(const float &altitudine);
    // Colore della mappa geografica: altitudine, tundra alle alte latitudini e neve
    // sopra la linea delle nevi, che scende andando verso i poli.
    QRgb coloreGeografico(float altitudine, double latitudine);

    QString calcolaLocatoreMouse(QMouseEvent *event);
    void clessidra(QPainter &painter);
    QPointF mapToWidget(float xNorm, float yNorm) const;


    std::shared_ptr<const DatiMappa> m_dati;

    // Immagine delle celle e dei bordi alla dimensione del widget: si ridisegna solo
    // quando cambiano dati, tipo di mappa o dimensione, non a ogni paintEvent.
    QImage m_cache;
    bool m_cacheValida;
    tipoMappa m_cacheTipo;

    // Linee dei QSO e perni, disegnati su uno strato trasparente tenuto da parte:
    // si rifà solo quando cambiano le linee, la zona o la dimensione.
    QImage m_lineeCache;
    bool m_lineeValide = false;

    QTimer *m_animTimer; // anima la clessidra durante il caricamento
    bool m_inCaricamento = false; // la mappa vecchia resta visibile, attenuata, sotto la clessidra

    // Zona chiesta dall'utente: quella caricata è la stessa allargata alle proporzioni
    // del widget. A ogni ridimensionamento si ricarica la stessa zona chiesta.
    Vista m_richiesta;
    QTimer *m_resizeTimer;

    QList<Linee> *linee;
    Vista m_vista; // zona dei dati mostrati
    QString stato;

    GeoDB *geo;
    DatabaseManager *db;

    QElapsedTimer timer;

    tipoMappa tipomappa;

    QWidget *mappaConfigWidget;

    QThread *loaderThread;
    QMutex loaderMutex;
    QWaitCondition loaderCv;
    bool loaderRunning;
    bool hasPendingRequest;
    MatriceLoadRequest pendingRequest;
    int lastRequestId;
};

#endif // MAPPA_H
