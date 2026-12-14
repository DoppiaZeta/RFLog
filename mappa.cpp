#include <QPainterPath>
#include <QSet>
#include <QHash>
#include <QtConcurrent>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <cstring>

#include "mappa.h"

Mappa::Mappa(GeoDB *geoDb, QWidget *mappaConfig, QWidget *parent)
    : QWidget(parent), m_cacheValida(false), m_cacheTipo(tipoMappa::geografica), linee(new QVector<Linee>()), loaderThread(nullptr), loaderRunning(false), hasPendingRequest(false), lastRequestId(0) {
    geo = geoDb;
    db = geo->database();
    mappaConfigWidget = mappaConfig;
    timer.start();
    tipomappa = tipoMappa::geografica;
    stato = "Italy";

    // La clessidra si anima a ~25 fps solo durante il caricamento.
    m_animTimer = new QTimer(this);
    m_animTimer->setInterval(40);
    connect(m_animTimer, &QTimer::timeout, this, QOverload<>::of(&QWidget::update));
    m_animTimer->start();
    m_inCaricamento = true;

    m_resizeTimer = new QTimer(this);
    m_resizeTimer->setSingleShot(true);
    m_resizeTimer->setInterval(250);
    connect(m_resizeTimer, &QTimer::timeout, this, [this]() { avviaCaricamento(false); });

    // Abbastanza piccola da far stare la finestra anche su schermi piccoli.
    setMinimumSize(240, 180);
}

Mappa::~Mappa() {
    stopLoaderThread();
    delete linee;
}

Mappa::Vista Mappa::vistaDaLocatori(const QString &ovest, const QString &est) {
    Vista v;
    if (!Coordinate::validaLocatore(ovest) || !Coordinate::validaLocatore(est))
        return v;
    int lonOvest, latOvest, lonEst, latEst;
    Coordinate::toRowCol(ovest, lonOvest, latOvest);
    Coordinate::toRowCol(est, lonEst, latEst);
    v.lon0 = qBound(0, lonOvest, colonnePerRiga - 1);
    int larghezza = qBound(0, lonEst, colonnePerRiga - 1) - v.lon0;
    if (larghezza < 0)
        larghezza += colonnePerRiga; // attraversa l'antimeridiano
    v.nLon = larghezza + 1;
    v.lat0 = qBound(0, qMin(latOvest, latEst), righePerColonna - 1);
    v.lat1 = qBound(0, qMax(latOvest, latEst), righePerColonna - 1);
    return v;
}

double Mappa::lonVicina(double lon, double riferimento) {
    const double giro = colonnePerRiga;
    return lon + giro * std::round((riferimento - lon) / giro);
}

void Mappa::setMatrice(const QString& locatore_da, const QString& locatore_a) {
    const Vista v = vistaDaLocatori(locatore_da, locatore_a);
    if (!v.valida())
        return;
    m_richiesta = v;
    avviaCaricamento(true);
}

void Mappa::centraSu(const QString &locatore, int mezzoLato) {
    if (!Coordinate::validaLocatore(locatore))
        return;
    int lon, lat;
    Coordinate::toRowCol(locatore, lon, lat);
    mezzoLato = qMax(1, mezzoLato);
    Vista v;
    v.nLon = qMin(2 * mezzoLato + 1, colonnePerRiga);
    v.lon0 = ((lon - mezzoLato) % colonnePerRiga + colonnePerRiga) % colonnePerRiga;
    v.lat0 = lat - mezzoLato;
    v.lat1 = lat + mezzoLato;
    // In latitudine non si gira: si sposta la zona dentro il reticolo.
    if (v.lat0 < 0) { v.lat1 -= v.lat0; v.lat0 = 0; }
    if (v.lat1 > righePerColonna - 1) { v.lat0 -= v.lat1 - (righePerColonna - 1); v.lat1 = righePerColonna - 1; }
    v.lat0 = qMax(0, v.lat0);
    m_richiesta = v;
    avviaCaricamento(true);
}

void Mappa::adattaAspetto(Vista &v) const {
    if (!v.valida() || width() <= 0 || height() <= 0)
        return;

    // Una cella è 1/12° di longitudine per 1/24° di latitudine: sul terreno è larga
    // 2*cos(lat) volte la sua altezza. Per non deformare la mappa, il rapporto
    // celle in larghezza / celle in altezza deve essere (W/H) / (2*cos(lat)).
    const double latCentro = (v.lat0 + v.lat1 + 1) / 2.0 / 24.0 - 90.0;
    const double cosLat = qMax(0.2, std::cos(qDegreesToRadians(latCentro)));
    const double rapportoVoluto = (static_cast<double>(width()) / height()) / (2.0 * cosLat);
    const double nLon = v.nLon;
    const double nLat = v.nLat();

    if (nLon / nLat < rapportoVoluto) {
        // Più larga: in longitudine il mondo gira, si allarga fino al giro completo.
        const int nuova = qMin(colonnePerRiga, static_cast<int>(std::ceil(nLat * rapportoVoluto)));
        const int extra = nuova - v.nLon;
        if (extra > 0) {
            v.lon0 = ((v.lon0 - extra / 2) % colonnePerRiga + colonnePerRiga) % colonnePerRiga;
            v.nLon = nuova;
        }
    } else {
        const int extra = static_cast<int>(std::ceil(nLon / rapportoVoluto)) - v.nLat();
        v.lat0 -= extra / 2;
        v.lat1 += extra - extra / 2;
        // Se si esce dal reticolo si sposta la zona invece di tagliarla (così restano le proporzioni).
        if (v.lat0 < 0) { v.lat1 -= v.lat0; v.lat0 = 0; }
        if (v.lat1 > righePerColonna - 1) { v.lat0 -= v.lat1 - (righePerColonna - 1); v.lat1 = righePerColonna - 1; }
        v.lat0 = qMax(0, v.lat0);
    }
}

void Mappa::avviaCaricamento(bool mostraClessidra) {
    if (!m_richiesta.valida())
        return;

    Vista vista = m_richiesta;
    adattaAspetto(vista);

    if (mostraClessidra) {
        // La mappa attuale resta visibile, attenuata, finché arriva quella nuova.
        if (!m_inCaricamento)
            timer.start();
        m_inCaricamento = true;
        m_animTimer->start();
        update();
    }

    startLoaderThread();

    MatriceLoadRequest request;
    request.vista = vista;
    request.stato = stato;
    request.tipo = tipomappa;
    request.linee = *linee;

    {
        QMutexLocker lock(&loaderMutex);
        request.requestId = ++lastRequestId;
        pendingRequest = request;
        hasPendingRequest = true;
    }

    loaderCv.wakeOne();
}

void Mappa::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    // Durante il ridimensionamento si allarga l'immagine attuale; a fine ridimensionamento
    // si ricarica la stessa zona con le nuove proporzioni, senza clessidra.
    if (m_richiesta.valida())
        m_resizeTimer->start();
}

void Mappa::startLoaderThread() {
    QMutexLocker lock(&loaderMutex);
    if (loaderRunning) {
        return;
    }

    loaderRunning = true;
    loaderThread = QThread::create([this]() {
        loaderLoop();
    });
    loaderThread->start();
}

void Mappa::stopLoaderThread() {
    QThread *threadToStop = nullptr;

    {
        QMutexLocker lock(&loaderMutex);
        if (!loaderRunning) {
            return;
        }

        loaderRunning = false;
        hasPendingRequest = false;
        threadToStop = loaderThread;
        loaderThread = nullptr;
    }

    loaderCv.wakeOne();

    if (threadToStop) {
        threadToStop->wait();
        delete threadToStop;
    }
}

void Mappa::loaderLoop() {
    while (true) {
        MatriceLoadRequest request;

        {
            QMutexLocker lock(&loaderMutex);
            while (loaderRunning && !hasPendingRequest) {
                loaderCv.wait(&loaderMutex);
            }

            if (!loaderRunning) {
                return;
            }

            request = pendingRequest;
            hasPendingRequest = false;
        }

        std::shared_ptr<DatiMappa> nuoviDati = caricaMatriceDaDb(request);

        MatriceLoadResult result{nuoviDati, request.vista, request.requestId};

        QMetaObject::invokeMethod(this, [this, result]() {
            {
                QMutexLocker lock(&loaderMutex);
                if (result.requestId != lastRequestId) {
                    return; // richiesta superata da una più recente: i dati si liberano da soli
                }
            }

            m_dati = result.dati;
            m_cacheValida = false;
            m_inCaricamento = false;
            m_animTimer->stop();
            m_vista = result.vista;
            m_lineeValide = false;

            update();
            emit matriceCaricata();
            // Lato ovest (a sud) e lato est (a nord): rimessi in setMatrice danno la stessa zona.
            emit matriceDaA(Coordinate::fromRowCol(m_vista.lon0, m_vista.lat0),
                            Coordinate::fromRowCol(m_vista.lonEst(), m_vista.lat1));
        }, Qt::QueuedConnection);
    }
}

void Mappa::addLinea(const Linee l, bool refresh) {
    if (!linee->contains(l) && Coordinate::validaLocatore(l.locatore_da) && Coordinate::validaLocatore(l.locatore_a)) {
        linee->append(l);
        m_lineeValide = false;
        if(refresh)
            update();
    }
}

void Mappa::delLinea(const Linee l) {
    if (linee->removeOne(l)) {
        m_lineeValide = false;
        update();
    }
}

void Mappa::delAllLinee(bool refresh) {
    linee->clear();
    m_lineeValide = false;
    if(refresh)
        update();
}

void Mappa::setTipoMappa(tipoMappa t, bool ricarica) {
    tipomappa = t;
    m_cacheValida = false;
    if(ricarica)
        reload();
    else
        update();
}

std::shared_ptr<Mappa::DatiMappa> Mappa::caricaMatriceDaDb(const MatriceLoadRequest &request) {
    // Nel database: id = lon * 4320 + lat. Ogni colonna a schermo è una longitudine
    // (lon0 + j*passo) % 4320, quindi la zona può attraversare l'antimeridiano.
    const Vista &vista = request.vista;
    const int cLeft = vista.lat0;
    const int cRight = vista.lat1;

    // Determina il numero totale di colonne e righe
    const int totalCols = vista.nLat();
    const int totalRows = vista.nLon;

    // Calcola il passo di riduzione per mantenere il numero di celle entro un limite.
    const int maxCells = request.maxCelle;
    const int maxAxis = request.maxAsse;
    const double totalCells = static_cast<double>(totalCols) * static_cast<double>(totalRows);
    const double scale = (totalCells > maxCells) ? qSqrt(totalCells / maxCells) : 1.0;

    auto calculateStep = [scale, maxAxis](int total) -> int {
        int step = qMax(1, static_cast<int>(qCeil(scale)));
        if (total / step > maxAxis) {
            step = qMax(step, static_cast<int>(qCeil(static_cast<double>(total) / maxAxis)));
        }
        return step;
    };

    const int colStep = calculateStep(totalCols); // passo in latitudine
    const int rowStep = calculateStep(totalRows); // passo in longitudine

    const bool includeConfini = (
        request.tipo == tipoMappa::stati ||
        request.tipo == tipoMappa::regioni ||
        request.tipo == tipoMappa::provincie ||
        request.tipo == tipoMappa::comuni
        );

    auto dati = std::make_shared<DatiMappa>();
    dati->tabelle = geo->tabelle();
    const GeoTabelle &tab = *dati->tabelle;

    const qint32 statoFiltro = includeConfini ? tab.trovaGruppo(0, {request.stato}) : 0;

    // Dettaglio della mappa politica in base all'ampiezza mostrata (gradi di longitudine):
    // da lontano si distinguono solo gli stati, avvicinandosi regioni, province e comuni.
    const double gradiLon = totalRows / 12.0;
    dati->dettaglio = gradiLon > 50 ? 0 : gradiLon > 12 ? 1 : gradiLon > 3 ? 2 : 3;

    const int righe = (cRight - cLeft) / colStep + 1;     // latitudine, da nord a sud
    const int colonne = (vista.nLon - 1) / rowStep + 1;   // longitudine, da ovest a est
    const int celle = righe * colonne;
    dati->righe = righe;
    dati->colonne = colonne;
    dati->latNord = cRight;
    dati->passoLat = colStep;
    dati->conConfini = includeConfini;
    dati->area.fill(0, celle);
    dati->altezza.fill(0.0f, celle);

    qint32 *pArea = dati->area.data();
    float *pAltezza = dati->altezza.data();

    // Una query per colonna a schermo: le celle di una longitudine sono un intervallo
    // contiguo di id, letto direttamente dalla chiave primaria.
    const QString sql = QStringLiteral(
        "SELECT id, area, altezza FROM locatori WHERE id BETWEEN ? AND ? AND (? - id) % ? = 0");

    // Blocchi di colonne: ogni blocco usa una sola connessione e una sola query preparata.
    const int numBlocchi = qBound(1, QThread::idealThreadCount() * 2, colonne);
    QVector<QPair<int, int>> blocchi;
    blocchi.reserve(numBlocchi);
    for (int b = 0; b < numBlocchi; b++) {
        const int da = colonne * b / numBlocchi;
        const int a = colonne * (b + 1) / numBlocchi;
        if (a > da)
            blocchi.append(qMakePair(da, a));
    }

    QtConcurrent::blockingMap(blocchi, [&](const QPair<int, int> &blocco) {
        {
            std::unique_ptr<QSqlQuery> q(db->getQueryBind());
            q->setForwardOnly(true);
            q->prepare(sql);

            for (int j = blocco.first; j < blocco.second; j++) {
                const int lon = (vista.lon0 + j * rowStep) % colonnePerRiga;
                const qint64 base = qint64(lon) * GeoDB::Lato;
                q->bindValue(0, base + cLeft);
                q->bindValue(1, base + cRight);
                q->bindValue(2, base + cRight);
                q->bindValue(3, colStep);

                if (!q->exec()) {
                    qWarning() << "Errore caricamento mappa:" << q->lastError().text();
                    continue;
                }

                while (q->next()) {
                    const qint32 area = q->value(1).toInt();
                    if (statoFiltro && (area <= 0 || area >= tab.aree.size() || tab.aree[area].id[0] != statoFiltro))
                        continue;
                    const int i = static_cast<int>((base + cRight - q->value(0).toLongLong()) / colStep);
                    const int idx = i * colonne + j;
                    pArea[idx] = area;
                    pAltezza[idx] = q->value(2).toFloat();
                }
            }
        }

        // Una connessione per blocco, chiusa alla fine (la query è già distrutta).
        db->releaseConnection();
    });

    db->cleanUpConnections();

    if (includeConfini) {
        // Gruppi che contengono la destinazione di una linea: si colorano di giallo.
        QSet<quint64> gialli[4];
        if (!request.linee.isEmpty()) {
            std::unique_ptr<QSqlQuery> q(db->getQueryBind());
            q->setForwardOnly(true);
            q->prepare("SELECT area FROM locatori WHERE id = ?");
            for (const Linee &linea : request.linee) {
                const int id = GeoDB::idCella(linea.locatore_a);
                if (id < 0)
                    continue;
                q->bindValue(0, id);
                if (!q->exec() || !q->next())
                    continue;
                const qint32 area = q->value(0).toInt();
                if (area <= 0 || area >= tab.aree.size())
                    continue;
                for (int livello = 0; livello < 4; livello++) {
                    // Come prima: si evidenzia un livello solo se la destinazione ce l'ha.
                    if (tab.aree[area].id[livello])
                        gialli[livello].insert(tab.firma(area, livello));
                }
            }
        }
        // La connessione di questo thread (vive a lungo) si chiude subito.
        db->releaseConnection();

        dati->giallo.fill(0, celle);
        if (!gialli[0].isEmpty()) {
            QHash<qint32, quint8> perArea;
            for (int idx = 0; idx < celle; idx++) {
                const qint32 area = pArea[idx];
                if (!area)
                    continue;
                auto it = perArea.constFind(area);
                if (it == perArea.constEnd()) {
                    quint8 g = 0;
                    for (int livello = 0; livello < 4; livello++) {
                        if (gialli[livello].contains(tab.firma(area, livello)))
                            g |= (1 << livello);
                    }
                    it = perArea.insert(area, g);
                }
                dati->giallo[idx] = it.value();
            }
        }
    }

    return dati;
}

bool Mappa::contiene(const QString &locatore) const {
    if (!m_dati || !m_vista.valida() || !Coordinate::validaLocatore(locatore))
        return false;
    int lon, lat;
    Coordinate::toRowCol(locatore, lon, lat);
    const int daOvest = ((lon - m_vista.lon0) % colonnePerRiga + colonnePerRiga) % colonnePerRiga;
    return daOvest < m_vista.nLon && lat >= m_vista.lat0 && lat <= m_vista.lat1;
}

namespace {
// Quota della linea delle nevi perenni in metri, per latitudine (valori indicativi:
// ~5200 m ai tropici, ~5500 m in Tibet, ~2700 m sulle Alpi, ~650 m in Groenlandia a 70°). Nell'emisfero
// sud scende prima e l'Antartide è tutta ghiacciata.
double lineaNevi(double lat) {
    static const double nord[][2] = {{0, 5200}, {25, 5600}, {35, 5500}, {40, 4300}, {43, 3400}, {46, 2700},
                                     {50, 2200}, {60, 1400}, {65, 1000}, {70, 650}, {75, 350}, {80, 150}, {90, 0}};
    static const double sud[][2] = {{0, 5300}, {30, 4600}, {40, 2400}, {50, 1200}, {55, 700}, {60, 0}, {90, 0}};
    const double a = std::abs(lat);
    const auto &t = lat >= 0 ? nord : sud;
    const int n = lat >= 0 ? int(std::size(nord)) : int(std::size(sud));
    for (int i = 1; i < n; i++) {
        if (a <= t[i][0]) {
            const double f = (a - t[i - 1][0]) / (t[i][0] - t[i - 1][0]);
            return t[i - 1][1] + f * (t[i][1] - t[i - 1][1]);
        }
    }
    return 0;
}

QRgb mescola(QRgb a, QRgb b, double t) {
    t = std::clamp(t, 0.0, 1.0);
    return qRgb(qRound(qRed(a) + t * (qRed(b) - qRed(a))),
                qRound(qGreen(a) + t * (qGreen(b) - qGreen(a))),
                qRound(qBlue(a) + t * (qBlue(b) - qBlue(a))));
}
}

QRgb Mappa::coloreGeografico(float altitudine, double latitudine) {
    QRgb c = calcolaColoreAltitudine(altitudine).rgb();

    // Tundra: oltre i 55° il verde delle pianure sfuma verso un bruno-grigio.
    const double a = std::abs(latitudine);
    if (a > 55.0)
        c = mescola(c, qRgb(146, 140, 112), (a - 55.0) / 15.0 * 0.85);

    // Verso i poli tutto diventa più bianco, anche in pianura: da 62° cresce fino a
    // quasi bianco oltre gli 80° (ghiacci, neve per gran parte dell'anno).
    if (a > 62.0)
        c = mescola(c, qRgb(236, 242, 248), (a - 62.0) / 20.0 * 0.9);

    // Neve: sfuma in bianco nei 500 m sopra la linea delle nevi.
    const double linea = lineaNevi(latitudine);
    const double neve = (altitudine - linea) / 500.0;
    if (neve > 0.0) {
        // Un filo di azzurro più in basso, bianco pieno più in alto.
        const QRgb bianco = mescola(qRgb(222, 232, 242), qRgb(250, 252, 255), (altitudine - linea) / 2000.0);
        c = mescola(c, bianco, neve);
    }
    return c;
}

QColor Mappa::calcolaColoreAltitudine(const float &altitudine) {
    // Definizione dei range di altitudine e colori associati
    const float pianuraMax = 100.0f;  // Fino a 200 metri - Verde
    const float collinaMax = 500.0f;  // Fino a 800 metri - Giallo
    const float montagnaMax = 2000.0f; // Fino a 2000 metri - Marrone
    const float montagnaAltaMax = 8000.0f; // Oltre 4000 metri - Grigio neve

    QColor pianuraColor(28, 100, 28); // Verde più scuro e profondo
    QColor collinaColor(189, 183, 107); // Verde-giallo oliva
    QColor montagnaColor(139, 69, 19);  // Marrone (montagna)
    QColor montagnaAltaColor(240, 248, 255); // Bianco azzurrato (Alice Blue)


    // Se l'altitudine è inferiore alla pianura
    if (altitudine <= pianuraMax) {
        return pianuraColor;
    }
    // Se l'altitudine è tra pianura e collina
    else if (altitudine <= collinaMax) {
        float t = (altitudine - pianuraMax) / (collinaMax - pianuraMax);
        return QColor(
            pianuraColor.red() + t * (collinaColor.red() - pianuraColor.red()),
            pianuraColor.green() + t * (collinaColor.green() - pianuraColor.green()),
            pianuraColor.blue() + t * (collinaColor.blue() - pianuraColor.blue())
            );
    }
    // Se l'altitudine è tra collina e montagna
    else if (altitudine <= montagnaMax) {
        float t = (altitudine - collinaMax) / (montagnaMax - collinaMax);
        return QColor(
            collinaColor.red() + t * (montagnaColor.red() - collinaColor.red()),
            collinaColor.green() + t * (montagnaColor.green() - collinaColor.green()),
            collinaColor.blue() + t * (montagnaColor.blue() - collinaColor.blue())
            );
    }
    // Se l'altitudine è tra montagna e montagna alta
    else if (altitudine <= montagnaAltaMax) {
        float t = (altitudine - montagnaMax) / (montagnaAltaMax - montagnaMax);
        return QColor(
            montagnaColor.red() + t * (montagnaAltaColor.red() - montagnaColor.red()),
            montagnaColor.green() + t * (montagnaAltaColor.green() - montagnaColor.green()),
            montagnaColor.blue() + t * (montagnaAltaColor.blue() - montagnaColor.blue())
            );
    }
    // Se l'altitudine è superiore alla montagna alta
    else {
        return montagnaAltaColor;
    }
}

void Mappa::clessidra(QPainter &painter) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);

    // Ciclo: la sabbia scende per l'85% del tempo, poi la clessidra si capovolge.
    const double ciclo = 2400.0;
    const double fase = std::fmod(static_cast<double>(timer.elapsed()), ciclo) / ciclo;
    const double scesa = fase < 0.85 ? fase / 0.85 : 1.0;
    double angolo = 0.0;
    if (fase >= 0.85) {
        const double t = (fase - 0.85) / 0.15;
        angolo = 180.0 * (t < 0.5 ? 2 * t * t : 1 - std::pow(-2 * t + 2, 2) / 2); // ease in-out
    }

    // Riquadro al centro
    const QRectF card(QPointF(width() / 2.0 - 70, height() / 2.0 - 78), QSizeF(140, 156));
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 40));
    painter.drawRoundedRect(card.translated(0, 3), 14, 14);
    painter.setBrush(QColor(17, 34, 56, 215));
    painter.drawRoundedRect(card, 14, 14);

    painter.translate(card.center().x(), card.top() + 66);
    painter.rotate(angolo);

    const double W = 22, H = 40, collo = 2.6;
    QPainterPath vetro;
    vetro.moveTo(-W, -H);
    vetro.lineTo(W, -H);
    vetro.cubicTo(W, -H * 0.35, collo, -H * 0.18, collo, 0);
    vetro.cubicTo(collo, H * 0.18, W, H * 0.35, W, H);
    vetro.lineTo(-W, H);
    vetro.cubicTo(-W, H * 0.35, -collo, H * 0.18, -collo, 0);
    vetro.cubicTo(-collo, -H * 0.18, -W, -H * 0.35, -W, -H);
    vetro.closeSubpath();

    // Vetro
    painter.setBrush(QColor(255, 255, 255, 28));
    painter.drawPath(vetro);

    // Sabbia
    QLinearGradient sabbia(0, -H, 0, H);
    sabbia.setColorAt(0.0, QColor(255, 214, 102));
    sabbia.setColorAt(1.0, QColor(230, 160, 50));
    painter.save();
    painter.setClipPath(vetro);
    painter.setBrush(sabbia);
    const double sopra = H * 0.82 * (1.0 - scesa);
    if (sopra > 0.5) {
        // Superficie leggermente incavata al centro, dove la sabbia scende.
        QPainterPath s;
        s.moveTo(-W, -sopra);
        s.quadTo(0, -sopra + qMin(sopra, 6.0), W, -sopra);
        s.lineTo(W, 0);
        s.lineTo(-W, 0);
        s.closeSubpath();
        painter.drawPath(s);
    }
    const double sotto = H * 0.82 * scesa;
    if (sotto > 0.5) {
        // Mucchietto con la punta al centro.
        QPainterPath m;
        m.moveTo(-W, H);
        m.lineTo(-W, H - sotto * 0.55);
        m.quadTo(0, H - sotto * 1.25, W, H - sotto * 0.55);
        m.lineTo(W, H);
        m.closeSubpath();
        painter.drawPath(m);
    }
    if (scesa > 0.0 && scesa < 1.0 && angolo == 0.0) {
        QPen filo(QColor(255, 205, 90));
        filo.setWidthF(1.6);
        painter.setPen(filo);
        painter.drawLine(QPointF(0, -1), QPointF(0, H - sotto * 0.9));
    }
    painter.restore();

    // Contorno e riflesso del vetro
    QPen bordo(QColor(255, 255, 255, 200));
    bordo.setWidthF(1.8);
    painter.setPen(bordo);
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(vetro);
    QPen riflesso(QColor(255, 255, 255, 90));
    riflesso.setWidthF(2.2);
    riflesso.setCapStyle(Qt::RoundCap);
    painter.setPen(riflesso);
    QPainterPath r;
    r.moveTo(-W + 5, -H + 6);
    r.cubicTo(-W + 5, -H * 0.5, -W * 0.45, -H * 0.3, -W * 0.3, -H * 0.22);
    painter.drawPath(r);

    // Tappi di legno
    QLinearGradient legno(0, -4, 0, 4);
    legno.setColorAt(0.0, QColor(150, 105, 70));
    legno.setColorAt(1.0, QColor(95, 62, 40));
    painter.setPen(Qt::NoPen);
    for (double y : {-H - 3.5, H + 3.5}) {
        painter.save();
        painter.translate(0, y);
        painter.setBrush(legno);
        painter.drawRoundedRect(QRectF(-W - 7, -4, 2 * W + 14, 8), 3, 3);
        painter.restore();
    }
    painter.restore();

    // Scritta
    painter.save();
    painter.setPen(QColor(230, 236, 245));
    QFont f = painter.font();
    f.setPointSizeF(f.pointSizeF() * 0.95);
    painter.setFont(f);
    painter.drawText(QRectF(card.left(), card.bottom() - 34, card.width(), 26), Qt::AlignCenter, tr("Caricamento…"));
    painter.restore();
}

QPointF Mappa::mapToWidget(float xNorm, float yNorm) const {
    float x = (xNorm + 1.0f) * 0.5f * width();
    float y = (1.0f - (yNorm + 1.0f) * 0.5f) * height();
    return QPointF(x, y);
}

QString Mappa::calcolaLocatoreMouse(QMouseEvent *event) {
    if (!m_vista.valida() || width() <= 0 || height() <= 0)
        return QString();
    const QPointF pos = event->position();
    const double fx = qBound(0.0, pos.x() / width(), 1.0);
    const double fy = qBound(0.0, 1.0 - pos.y() / height(), 1.0);
    const int daOvest = qMin(m_vista.nLon - 1, static_cast<int>(fx * m_vista.nLon));
    const int lat = qMin(m_vista.lat1, m_vista.lat0 + static_cast<int>(fy * m_vista.nLat()));
    return Coordinate::fromRowCol((m_vista.lon0 + daOvest) % colonnePerRiga, lat);
}

void Mappa::mousePressEvent(QMouseEvent *event) {
    // Controlla se è stato premuto il pulsante destro del mouse
    if(event->button() == Qt::RightButton) {
        QString loc = calcolaLocatoreMouse(event);
        if(Coordinate::validaLocatore(loc))
            emit mouseLocatoreDPPCLK(loc);
        return; // Ritorna subito per evitare di eseguire altro codice
    }

    // Tratta il clic sinistro normalmente
    if(event->button() == Qt::LeftButton) {
        QString loc = calcolaLocatoreMouse(event);
        if(Coordinate::validaLocatore(loc))
            emit mouseLocatore(loc);
    }
}

void Mappa::mouseDoubleClickEvent(QMouseEvent *event) {
    QString loc = calcolaLocatoreMouse(event);
    if(Coordinate::validaLocatore(loc))
        emit mouseLocatoreDPPCLK(loc);
    return; // Ritorna subito per evitare di eseguire altro codice
}

void Mappa::adattaMappaLinee() {
    QVector<int> lon;
    int latMin = righePerColonna, latMax = -1;
    for (const Linee &l : *linee) {
        for (const QString &loc : {l.locatore_da, l.locatore_a}) {
            if (!Coordinate::validaLocatore(loc))
                continue;
            int x, y;
            Coordinate::toRowCol(loc, x, y);
            lon.append(x);
            latMin = qMin(latMin, y);
            latMax = qMax(latMax, y);
        }
    }
    if (lon.isEmpty())
        return;

    // La zona più stretta che contiene tutte le longitudini: si lascia fuori il buco
    // più grande fra due longitudini vicine, anche quello che attraversa l'antimeridiano.
    std::sort(lon.begin(), lon.end());
    int inizio = lon.first();
    int buco = lon.first() + colonnePerRiga - lon.last();
    for (int i = 1; i < lon.size(); i++) {
        if (lon[i] - lon[i - 1] > buco) {
            buco = lon[i] - lon[i - 1];
            inizio = lon[i];
        }
    }

    const int margine = 50;
    Vista v;
    v.nLon = qMin(colonnePerRiga, colonnePerRiga - buco + 1 + 2 * margine);
    v.lon0 = ((inizio - margine) % colonnePerRiga + colonnePerRiga) % colonnePerRiga;
    v.lat0 = qMax(0, latMin - margine);
    v.lat1 = qMin(righePerColonna - 1, latMax + margine);
    m_richiesta = v;
    avviaCaricamento(true);
}

void Mappa::disegnaPerno(QPainter &painter, const QPointF &punta) {
    // Perno a goccia con la punta sul locatore, dimensione fissa in pixel.
    const double R = 7.0;
    const QPointF testa(punta.x(), punta.y() - 16.0);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);

    // Ombra appoggiata a terra
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 45));
    painter.drawEllipse(QPointF(punta.x() + 2.5, punta.y()), 6.5, 2.4);
    painter.setBrush(QColor(0, 0, 0, 35));
    painter.drawEllipse(QPointF(punta.x() + 2.0, punta.y()), 3.5, 1.4);

    QPainterPath goccia;
    goccia.moveTo(punta);
    goccia.cubicTo(punta.x() - 1.5, punta.y() - 5.0, testa.x() - R, testa.y() + 6.0, testa.x() - R, testa.y());
    goccia.arcTo(QRectF(testa.x() - R, testa.y() - R, 2 * R, 2 * R), 180, -180);
    goccia.cubicTo(testa.x() + R, testa.y() + 6.0, punta.x() + 1.5, punta.y() - 5.0, punta.x(), punta.y());
    goccia.closeSubpath();

    QLinearGradient colore(testa.x() - R, testa.y() - R, testa.x() + R, punta.y());
    colore.setColorAt(0.0, QColor(255, 107, 107));
    colore.setColorAt(1.0, QColor(196, 30, 45));
    QPen bordo(QColor(110, 10, 20, 220));
    bordo.setWidthF(1.0);
    painter.setPen(bordo);
    painter.setBrush(colore);
    painter.drawPath(goccia);

    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    painter.drawEllipse(testa, 2.8, 2.8);
    painter.restore();
}

void Mappa::disegnaStazione(QPainter &painter, const QPointF &centro) {
    // La propria stazione: cerchio bianco con bordo scuro e centro rosso.
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    QPen bordo(QColor(60, 20, 30));
    bordo.setWidthF(1.4);
    painter.setPen(bordo);
    painter.setBrush(Qt::white);
    painter.drawEllipse(centro, 5.0, 5.0);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(214, 40, 57));
    painter.drawEllipse(centro, 2.3, 2.3);
    painter.restore();
}

namespace {
// Colori base degli stati (colore 1..6, 0 = grigio). Toni medi, così le varianti
// più chiare e più scure restano leggibili.
QColor coloreBaseStato(int colore) {
    switch (colore) {
    case 1: return QColor(132, 104, 170); // viola
    case 2: return QColor(74, 122, 178);  // blu
    case 3: return QColor(88, 142, 88);   // verde
    case 4: return QColor(204, 186, 92);  // giallo ocra
    case 5: return QColor(178, 128, 92);  // marrone sabbia
    case 6: return QColor(214, 128, 96);  // arancio corallo
    default: return QColor(160, 160, 160);
    }
}

// 10 varianti di un colore base (spostamento di tinta, saturazione, luminosità), scelte
// per essere ben distinguibili tra loro: i gruppi vicini hanno sempre varianti diverse.
QColor varianteColore(const QColor &base, int variante) {
    // Tinta spostata poco (al massimo ±0,035) per non confondersi con gli stati
    // di un altro colore base: le differenze stanno in luminosità e saturazione.
    static const float delta[10][3] = {
        { 0.000f,  0.00f,  0.00f},
        { 0.020f, -0.08f,  0.12f},
        {-0.020f,  0.08f, -0.10f},
        { 0.035f,  0.00f,  0.05f},
        {-0.035f,  0.00f, -0.05f},
        { 0.010f, -0.18f,  0.20f},
        {-0.010f,  0.12f, -0.16f},
        { 0.030f,  0.10f,  0.02f},
        {-0.030f, -0.12f,  0.08f},
        { 0.015f, -0.05f, -0.13f},
    };
    if (variante < 0 || variante > 9)
        return base;
    float h, s, l, a;
    base.getHslF(&h, &s, &l, &a);
    h = std::fmod(h + delta[variante][0] + 1.0f, 1.0f);
    s = std::clamp(s + delta[variante][1], 0.05f, 1.0f);
    l = std::clamp(l + delta[variante][2], 0.28f, 0.86f);
    QColor c;
    c.setHslF(h, s, l, a);
    return c;
}
}

QVector<QRgb> Mappa::calcolaColori(const DatiMappa &dati, tipoMappa tipo) {
    static const QRgb beige = qRgb(0xe0, 0xe0, 0xe0);
    static const QRgb giallo = qRgb(0xe0, 0xe0, 0x0);

    const GeoTabelle &tab = *dati.tabelle;
    const int celle = dati.righe * dati.colonne;
    QVector<QRgb> colori(celle, 0);

    // Le aree visibili sono poche rispetto alle celle: colore calcolato una volta per area.
    QHash<qint32, QRgb> memo;

    for (int idx = 0; idx < celle; idx++) {
        const qint32 area = dati.area[idx];
        if (!area)
            continue;

        switch (tipo) {
        case tipoMappa::polica: {
            auto it = memo.constFind(area);
            if (it == memo.constEnd()) {
                const qint32 stato = (area < tab.aree.size()) ? tab.aree[area].id[0] : 0;
                const QColor base = coloreBaseStato(stato ? tab.gruppi[0].at(stato).colore : 0);
                const int variante = dati.dettaglio > 0 ? tab.variante(area, dati.dettaglio) : -1;
                it = memo.insert(area, varianteColore(base, variante).rgb());
            }
            colori[idx] = it.value();
            break;
        }
        case tipoMappa::geografica: {
            const int riga = idx / dati.colonne;
            const double lat = (dati.latNord - riga * dati.passoLat + 0.5) / 24.0 - 90.0;
            colori[idx] = coloreGeografico(dati.altezza[idx], lat);
            break;
        }
        case tipoMappa::stati:
        case tipoMappa::regioni:
        case tipoMappa::provincie:
        case tipoMappa::comuni: {
            const int livello = static_cast<int>(tipo) - static_cast<int>(tipoMappa::stati);
            const bool g = dati.conConfini && (dati.giallo[idx] & (1 << livello));
            colori[idx] = g ? giallo : beige;
            break;
        }
        }
    }

    return colori;
}

void Mappa::costruisciCache() {
    const qreal dpr = devicePixelRatioF();
    const QSize px(qMax(1, qRound(width() * dpr)), qMax(1, qRound(height() * dpr)));
    m_cache = disegnaCelle(*m_dati, tipomappa, px, qMax(1, qRound(dpr)));
    m_cache.setDevicePixelRatio(dpr);
    m_cacheTipo = tipomappa;
    m_cacheValida = true;
}

QImage Mappa::disegnaCelle(const DatiMappa &d, tipoMappa tipo, const QSize &px, int spessore) {
    const int rows = d.righe;
    const int cols = d.colonne;
    const int larghezzaPx = px.width();
    const int altezzaPx = px.height();

    QImage img(larghezzaPx, altezzaPx, QImage::Format_RGB32);
    img.fill(QColor(108, 210, 231));

    const QVector<QRgb> colori = calcolaColori(d, tipo);

    // Bordi di ogni cella in pixel reali, calcolati una volta sola.
    QVector<int> xs(cols + 1);
    QVector<int> ys(rows + 1);
    for (int c = 0; c <= cols; c++)
        xs[c] = static_cast<int>(static_cast<qint64>(c) * larghezzaPx / cols);
    for (int r = 0; r <= rows; r++)
        ys[r] = static_cast<int>(static_cast<qint64>(r) * altezzaPx / rows);

    // Riempie le celle direttamente nei pixel: una riga di pixel per riga di celle,
    // poi copiata sulle altre righe di pixel della stessa cella.
    const qsizetype bytesRiga = img.bytesPerLine();
    for (int r = 0; r < rows; r++) {
        const int y0 = ys[r];
        const int y1 = ys[r + 1];
        if (y1 <= y0)
            continue;

        QRgb *linea = reinterpret_cast<QRgb *>(img.scanLine(y0));
        bool qualcosa = false;
        for (int c = 0; c < cols; c++) {
            const int idx = d.indice(r, c);
            if (!d.presente(idx))
                continue;
            const QRgb colore = colori[idx];
            for (int x = xs[c]; x < xs[c + 1]; x++)
                linea[x] = colore;
            qualcosa = true;
        }

        if (qualcosa) {
            for (int y = y0 + 1; y < y1; y++)
                std::memcpy(img.scanLine(y), linea, bytesRiga);
        }
    }

    // Griglia leggera e confini dei gruppi, in pixel dell'immagine.
    const bool griglia = cols <= 110;
    const bool useGroupBorders = (
        tipo == tipoMappa::stati ||
        tipo == tipoMappa::regioni ||
        tipo == tipoMappa::provincie ||
        tipo == tipoMappa::comuni
    );

    if (!griglia && !useGroupBorders)
        return img;

    const double cellWidth = larghezzaPx / static_cast<double>(cols);
    const double cellHeight = altezzaPx / static_cast<double>(rows);
    auto cellRect = [&](int row, int col) {
        const int left = static_cast<int>(std::floor(col * cellWidth));
        const int right = static_cast<int>(std::floor((col + 1) * cellWidth));
        const int top = static_cast<int>(std::floor(row * cellHeight));
        const int bottom = static_cast<int>(std::floor((row + 1) * cellHeight));
        return QRect(left, top, right - left, bottom - top);
    };
    auto presente = [&](int row, int col) {
        return row >= 0 && row < rows && col >= 0 && col < cols && d.presente(d.indice(row, col));
    };

    const int livello = useGroupBorders ? static_cast<int>(tipo) - static_cast<int>(tipoMappa::stati) : 0;
    auto sameGroup = [&](int r1, int c1, int r2, int c2) -> bool {
        if (!presente(r1, c1) || !presente(r2, c2))
            return false;
        const qint32 a1 = d.area[d.indice(r1, c1)];
        const qint32 a2 = d.area[d.indice(r2, c2)];
        return a1 == a2 || d.tabelle->firma(a1, livello) == d.tabelle->firma(a2, livello);
    };

    QVector<QLine> lineeGriglia;
    QVector<QLine> lineeConfini;

    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < cols; ++col) {
            if (!presente(row, col))
                continue;

            const QRect rc = cellRect(row, col);

            if (griglia && !rc.isEmpty()) {
                // Il contorno di ogni cella copriva rc più un pixel a destra e in basso; quel pixel
                // veniva poi coperto dalla cella successiva, se presente. Qui si disegna solo ciò che restava visibile.
                const int x2 = rc.left() + rc.width();
                const int y2 = rc.top() + rc.height();
                lineeGriglia.append(QLine(rc.left(), rc.top(), x2, rc.top()));
                lineeGriglia.append(QLine(rc.left(), rc.top() + 1, rc.left(), y2));
                if (!presente(row, col + 1))
                    lineeGriglia.append(QLine(x2, rc.top() + 1, x2, y2));
                if (!presente(row + 1, col))
                    lineeGriglia.append(QLine(rc.left() + 1, y2, x2 - 1, y2));
            }

            if (useGroupBorders) {
                if (col == 0 || !sameGroup(row, col, row, col - 1))
                    lineeConfini.append(QLine(rc.topLeft(), rc.bottomLeft()));
                if (row == 0 || !sameGroup(row, col, row - 1, col))
                    lineeConfini.append(QLine(rc.topLeft(), rc.topRight()));
                if (col + 1 == cols || !sameGroup(row, col, row, col + 1))
                    lineeConfini.append(QLine(rc.topRight(), rc.bottomRight()));
                if (row + 1 == rows || !sameGroup(row, col, row + 1, col))
                    lineeConfini.append(QLine(rc.bottomLeft(), rc.bottomRight()));
            }
        }
    }

    QPainter painter(&img);
    painter.setRenderHint(QPainter::Antialiasing, false);

    if (!lineeGriglia.isEmpty()) {
        QPen pen(QColor(0, 0, 0, 13));
        pen.setWidth(spessore);
        painter.setPen(pen);
        painter.drawLines(lineeGriglia);
    }

    if (!lineeConfini.isEmpty()) {
        QPen borderPen(QColor(0x80, 0x80, 0x80));
        borderPen.setWidth(spessore);
        painter.setPen(borderPen);
        painter.drawLines(lineeConfini);
    }
    painter.end();
    return img;
}

void Mappa::paintEvent(QPaintEvent *event) {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);

    if (!m_dati || m_dati->righe == 0 || m_dati->colonne == 0) {
        painter.fillRect(rect(), QColor(108, 210, 231));
        clessidra(painter);
        return;
    }

    const qreal dpr = devicePixelRatioF();
    if (!m_cacheValida
        || m_cacheTipo != tipomappa
        || m_cache.width() != qMax(1, qRound(width() * dpr))
        || m_cache.height() != qMax(1, qRound(height() * dpr))) {
        costruisciCache();
    }

    painter.drawImage(QPoint(0, 0), m_cache);

    if (m_vista.valida() && !linee->isEmpty()) {
        if (!m_lineeValide || m_lineeCache.size() != m_cache.size())
            costruisciLinee();
        painter.drawImage(QPoint(0, 0), m_lineeCache);
    }

    if (m_inCaricamento) {
        painter.fillRect(rect(), QColor(255, 255, 255, 70));
        clessidra(painter);
    }
}

void Mappa::costruisciLinee() {
    const qreal dpr = devicePixelRatioF();
    m_lineeCache = QImage(qMax(1, qRound(width() * dpr)), qMax(1, qRound(height() * dpr)), QImage::Format_ARGB32_Premultiplied);
    m_lineeCache.setDevicePixelRatio(dpr);
    m_lineeCache.fill(Qt::transparent);
    m_lineeValide = true;
    disegnaLinee(m_lineeCache);
}

void Mappa::disegnaLinee(QImage &dest) {
    const qreal dpr = dest.devicePixelRatio();
    const QSize dimensione = dest.size();

    const double larghezza = qMax(1, m_vista.nLon - 1);
    const double altezza = qMax(1, m_vista.nLat() - 1);
    const double centro = m_vista.lon0 + (m_vista.nLon - 1) / 2.0;

    QVector<QPainterPath> archi;
    QVector<QPair<QPointF, double>> frecce; // punto a metà arco e direzione
    QVector<QPointF> stazioni;
    QVector<QPointF> perni;
    QSet<quint64> visti;
    auto nuovo = [&visti](const QPointF &p, quint64 tipo) {
        const quint64 k = (tipo << 62) ^ (quint64(quint32(qRound(p.x()) + 100000)) << 31) ^ quint32(qRound(p.y()) + 100000);
        if (visti.contains(k))
            return false;
        visti.insert(k);
        return true;
    };

    for (const Linee& linea : *linee) {
        int x1, y1, x2, y2;
        Coordinate::toRowCol(linea.locatore_da, x1, y1);
        Coordinate::toRowCol(linea.locatore_a, x2, y2);

        // Il percorso più corto, anche attraverso l'antimeridiano, spostato di
        // un giro intero se così cade più vicino al centro della vista.
        const double lon1 = x1;
        const double lon2 = lonVicina(x2, lon1);
        const double meta = (lon1 + lon2) / 2.0;
        const double spostamento = lonVicina(meta, centro) - meta;

        const QPointF p1 = mapToWidget(static_cast<float>((lon1 + spostamento - m_vista.lon0) / larghezza * 2.0 - 1.0),
                                       static_cast<float>((y1 - m_vista.lat0) / altezza * 2.0 - 1.0));
        const QPointF p2 = mapToWidget(static_cast<float>((lon2 + spostamento - m_vista.lon0) / larghezza * 2.0 - 1.0),
                                       static_cast<float>((y2 - m_vista.lat0) / altezza * 2.0 - 1.0));

        if (nuovo(p1, 1))
            stazioni.append(p1);
        if (nuovo(p2, 2))
            perni.append(p2);

        const QPointF d = p2 - p1;
        const double lunghezza = std::hypot(d.x(), d.y());
        if (lunghezza < 2.0)
            continue;
        // Arco che si alza sempre verso nord (in alto), come le rotte sulle carte.
        QPointF normale(-d.y() / lunghezza, d.x() / lunghezza);
        if (normale.y() > 0 || (qFuzzyIsNull(normale.y()) && normale.x() < 0))
            normale = -normale;
        const QPointF controllo = (p1 + p2) / 2.0 + normale * (lunghezza * 0.2);
        QPainterPath arco(p1);
        arco.quadTo(controllo, p2);
        archi.append(arco);
        if (lunghezza > 60.0)
            frecce.append(qMakePair(arco.pointAtPercent(0.55), arco.angleAtPercent(0.55)));
    }

    QPainter painter(&dest);
    painter.setRenderHint(QPainter::Antialiasing, true);

    if (!archi.isEmpty()) {
        // Tratti opachi su uno strato, appoggiato poi con un po' di trasparenza: un tratto
        // largo e semitrasparente in Qt costa ~20 ms per linea, così meno di 1 ms.
        QImage strato(dimensione, QImage::Format_ARGB32_Premultiplied);
        strato.setDevicePixelRatio(dpr);
        strato.fill(Qt::transparent);
        {
            QPainter p(&strato);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setBrush(Qt::NoBrush);
            QPen alone(QColor(255, 255, 255));
            alone.setWidthF(4.5);
            alone.setCapStyle(Qt::RoundCap);
            p.setPen(alone);
            for (const QPainterPath &a : archi)
                p.drawPath(a);
            QPen tratto(QColor(214, 40, 57));
            tratto.setWidthF(2.0);
            tratto.setCapStyle(Qt::RoundCap);
            p.setPen(tratto);
            for (const QPainterPath &a : archi)
                p.drawPath(a);

            // Freccia della direzione a metà arco
            QPen bordoFreccia(QColor(255, 255, 255));
            bordoFreccia.setWidthF(1.2);
            bordoFreccia.setJoinStyle(Qt::RoundJoin);
            p.setPen(bordoFreccia);
            p.setBrush(QColor(214, 40, 57));
            for (const auto &f : frecce) {
                p.save();
                p.translate(f.first);
                p.rotate(-f.second);
                QPolygonF punta;
                punta << QPointF(8, 0) << QPointF(-5, -6) << QPointF(-2, 0) << QPointF(-5, 6);
                p.drawPolygon(punta);
                p.restore();
            }
        }
        painter.setOpacity(0.85);
        painter.drawImage(QPoint(0, 0), strato);
        painter.setOpacity(1.0);
    }

    for (const QPointF &s : stazioni)
        disegnaStazione(painter, s);
    for (const QPointF &p : perni)
        disegnaPerno(painter, p);
}

QImage Mappa::screenshotAltaRisoluzione() {
    if (!m_dati || !m_vista.valida() || width() <= 0 || height() <= 0)
        return QImage();

    // Fino a 4 volte la dimensione a schermo, senza superare ~16 milioni di pixel.
    const double massimoPixel = 16.0e6;
    const double scala = qBound(1.0, std::sqrt(massimoPixel / (double(width()) * height())), 4.0);
    const QSize px(qRound(width() * scala), qRound(height() * scala));

    // Stessa zona, con fino a una cella per pixel (al massimo 8 milioni di celle).
    MatriceLoadRequest request;
    request.vista = m_vista;
    request.stato = stato;
    request.tipo = tipomappa;
    request.linee = *linee;
    request.maxCelle = qMin(8000000, px.width() * px.height());
    request.maxAsse = qMax(px.width(), px.height());
    request.requestId = 0;

    QFutureWatcher<std::shared_ptr<DatiMappa>> osservatore;
    QEventLoop attesa;
    connect(&osservatore, &QFutureWatcherBase::finished, &attesa, &QEventLoop::quit);
    osservatore.setFuture(QtConcurrent::run([this, request]() { return caricaMatriceDaDb(request); }));
    if (!osservatore.isFinished())
        attesa.exec(QEventLoop::ExcludeUserInputEvents);
    const std::shared_ptr<DatiMappa> dati = osservatore.result();
    if (!dati || dati->righe == 0 || dati->colonne == 0)
        return QImage();

    // Confini spessi come a schermo, in proporzione.
    QImage img = disegnaCelle(*dati, tipomappa, px, qMax(1, qRound(scala)));
    img.setDevicePixelRatio(scala);
    if (!linee->isEmpty())
        disegnaLinee(img);
    img.setDevicePixelRatio(1.0);
    return img;
}

void Mappa::reload() {
    // Ricarica la stessa zona (dopo una modifica di colori o celle) senza clessidra.
    if (!m_richiesta.valida())
        m_richiesta = m_vista;
    avviaCaricamento(false);
}

QString Mappa::getStato() const {
    return stato;
}

void Mappa::setStato(const QString & s) {
    stato = s;
}

Mappa::tipoMappa Mappa::getTipo() const {
    return tipomappa;
}
