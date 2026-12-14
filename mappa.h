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

    void setMatrice(const QString& locatore_da, const QString& locatore_a);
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
    // Dati della mappa in array piatti: una cella per (riga, colonna) a schermo.
    // Le righe vanno da nord a sud, le colonne da ovest a est.
    struct DatiMappa {
        int righe = 0;
        int colonne = 0;
        bool conConfini = false; // celle filtrate sullo stato scelto (mappe stati/regioni/province/comuni)
        int dettaglio = 0;       // livello più fine distinto dai colori nella mappa politica

        // Istantanea di nomi e colori al momento del caricamento.
        std::shared_ptr<const GeoTabelle> tabelle;

        QVector<qint32> area;     // 0 = cella assente (mare o fuori dallo stato scelto)
        QVector<float> altezza;
        QVector<quint8> giallo;   // bit 0..3: il gruppo del livello contiene la destinazione di una linea

        int indice(int riga, int colonna) const { return riga * colonne + colonna; }
        bool presente(int idx) const { return area[idx] != 0; }
    };

    struct MatriceLoadRequest {
        QString locatoreDa;
        QString locatoreA;
        QString stato;
        tipoMappa tipo;
        QList<Linee> linee;
        int requestId;
    };

    struct MatriceLoadResult {
        std::shared_ptr<DatiMappa> dati;
        QString primoLocatore;
        QString ultimoLocatore;
        QString locatoreDa;
        QString locatoreA;
        int requestId;
    };

    std::shared_ptr<DatiMappa> caricaMatriceDaDb(const MatriceLoadRequest &request, QString &primo, QString &ultimo);
    void avviaCaricamento(bool mostraClessidra);
    void adattaAspetto(QString &da, QString &a) const;
    void startLoaderThread();
    void stopLoaderThread();
    void loaderLoop();

    void costruisciCache();
    QVector<QRgb> calcolaColori(const DatiMappa &dati, tipoMappa tipo);

    void drawLine(QPainter &painter, float x1f, float y1f, float x2f, float y2f);
    void drawPin(QPainter &painter, float x, float y);
    QColor calcolaColoreAltitudine(const float &altitudine);

    QString calcolaLocatoreMouse(QMouseEvent *event);
    void clessidra(QPainter &painter);
    QPointF mapToWidget(float xNorm, float yNorm) const;

    QPair<float, float> bezier(float t, const QVector<QPair<float, float>>& controlPoints);
    bool trovaStRePrCo(const Coordinate & dove, const Coordinate & cerca, tipoMappa tipoRicerca) const;

    std::shared_ptr<const DatiMappa> m_dati;

    // Immagine delle celle e dei bordi alla dimensione del widget: si ridisegna solo
    // quando cambiano dati, tipo di mappa o dimensione, non a ogni paintEvent.
    QImage m_cache;
    bool m_cacheValida;
    tipoMappa m_cacheTipo;

    QTimer *m_animTimer; // anima la clessidra durante il caricamento

    // Zona chiesta dall'utente: quella caricata è la stessa allargata alle proporzioni
    // del widget. A ogni ridimensionamento si ricarica la stessa zona chiesta.
    QString m_richiestaDa;
    QString m_richiestaA;
    QTimer *m_resizeTimer;

    QList<Linee> *linee;
    QString primoLocatore;
    QString ultimoLocatore;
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
