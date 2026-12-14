#include <QPainterPath>
#include <QSet>
#include <QHash>
#include <QtConcurrent>
#include <QtMath>
#include <cstring>

#include "mappa.h"

Mappa::Mappa(GeoDB *geoDb, QWidget *mappaConfig, QWidget *parent)
    : QWidget(parent), m_cacheValida(false), m_cacheTipo(tipoMappa::geografica), linee(new QVector<Linee>()), loaderThread(nullptr), loaderRunning(false), hasPendingRequest(false), lastRequestId(0) {
    geo = geoDb;
    db = geo->database();
    mappaConfigWidget = mappaConfig;
    primoLocatore = QString();
    ultimoLocatore = QString();
    timer.start();
    tipomappa = tipoMappa::geografica;
    stato = "Italy";

    // La clessidra si anima a ~25 fps solo mentre non ci sono dati da mostrare.
    m_animTimer = new QTimer(this);
    m_animTimer->setInterval(40);
    connect(m_animTimer, &QTimer::timeout, this, QOverload<>::of(&QWidget::update));
    m_animTimer->start();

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

void Mappa::setMatrice(const QString& locatore_da, const QString& locatore_a) {
    m_richiestaDa = locatore_da;
    m_richiestaA = locatore_a;
    avviaCaricamento(true);
}

void Mappa::adattaAspetto(QString &da, QString &a) const {
    if (!Coordinate::validaLocatore(da) || !Coordinate::validaLocatore(a) || width() <= 0 || height() <= 0)
        return;

    // "row" = longitudine, "col" = latitudine (vedi Coordinate::toRowCol)
    int lonDa, latDa, lonA, latA;
    Coordinate::toRowCol(da, lonDa, latDa);
    Coordinate::toRowCol(a, lonA, latA);
    int lon0 = qMin(lonDa, lonA), lon1 = qMax(lonDa, lonA);
    int lat0 = qMin(latDa, latA), lat1 = qMax(latDa, latA);

    // Una cella è 1/12° di longitudine per 1/24° di latitudine: sul terreno è larga
    // 2*cos(lat) volte la sua altezza. Per non deformare la mappa, il rapporto
    // celle in larghezza / celle in altezza deve essere (W/H) / (2*cos(lat)).
    const double latCentro = (lat0 + lat1 + 1) / 2.0 / 24.0 - 90.0;
    const double cosLat = qMax(0.2, std::cos(qDegreesToRadians(latCentro)));
    const double rapportoVoluto = (static_cast<double>(width()) / height()) / (2.0 * cosLat);
    const double nLon = lon1 - lon0 + 1;
    const double nLat = lat1 - lat0 + 1;

    if (nLon / nLat < rapportoVoluto) {
        const int extra = static_cast<int>(std::ceil(nLat * rapportoVoluto)) - static_cast<int>(nLon);
        lon0 -= extra / 2;
        lon1 += extra - extra / 2;
    } else {
        const int extra = static_cast<int>(std::ceil(nLon / rapportoVoluto)) - static_cast<int>(nLat);
        lat0 -= extra / 2;
        lat1 += extra - extra / 2;
    }

    // Se si esce dal reticolo, si sposta la zona invece di tagliarla (così restano le proporzioni).
    auto rientra = [](int &v0, int &v1) {
        if (v0 < 0) { v1 -= v0; v0 = 0; }
        if (v1 > colonnePerRiga - 1) { v0 -= v1 - (colonnePerRiga - 1); v1 = colonnePerRiga - 1; }
        v0 = qMax(0, v0);
    };
    rientra(lon0, lon1);
    rientra(lat0, lat1);

    da = Coordinate::fromRowCol(lon0, lat0);
    a = Coordinate::fromRowCol(lon1, lat1);
}

void Mappa::avviaCaricamento(bool mostraClessidra) {
    if (m_richiestaDa.isEmpty() || m_richiestaA.isEmpty())
        return;

    QString da = m_richiestaDa;
    QString a = m_richiestaA;
    adattaAspetto(da, a);

    if (mostraClessidra) {
        m_dati.reset();
        m_cacheValida = false;
        timer.start();
        m_animTimer->start();
        update();
    }

    startLoaderThread();

    MatriceLoadRequest request;
    request.locatoreDa = da;
    request.locatoreA = a;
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
    if (!m_richiestaDa.isEmpty())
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

        QString primo;
        QString ultimo;
        std::shared_ptr<DatiMappa> nuoviDati = caricaMatriceDaDb(request, primo, ultimo);

        MatriceLoadResult result{nuoviDati, primo, ultimo, request.locatoreDa, request.locatoreA, request.requestId};

        QMetaObject::invokeMethod(this, [this, result]() {
            {
                QMutexLocker lock(&loaderMutex);
                if (result.requestId != lastRequestId) {
                    return; // richiesta superata da una più recente: i dati si liberano da soli
                }
            }

            m_dati = result.dati;
            m_cacheValida = false;
            m_animTimer->stop();
            primoLocatore = result.primoLocatore;
            ultimoLocatore = result.ultimoLocatore;

            update();
            emit matriceCaricata();
            emit matriceDaA(result.locatoreDa, result.locatoreA);
        }, Qt::QueuedConnection);
    }
}

void Mappa::addLinea(const Linee l, bool refresh) {
    if (!linee->contains(l) && Coordinate::validaLocatore(l.locatore_da) && Coordinate::validaLocatore(l.locatore_a)) {
        linee->append(l);
        if(refresh)
            update();
    }
}

void Mappa::delLinea(const Linee l) {
    if (linee->removeOne(l)) {
        update();
    }
}

void Mappa::delAllLinee(bool refresh) {
    linee->clear();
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

std::shared_ptr<Mappa::DatiMappa> Mappa::caricaMatriceDaDb(const MatriceLoadRequest &request, QString &primo, QString &ultimo) {
    // Attenzione ai nomi: in Coordinate::toRowCol la "row" è l'indice di longitudine
    // e la "col" è l'indice di latitudine. Nel database: id = lon * 4320 + lat.
    int rowDa, colDa, rowA, colA;
    Coordinate::toRowCol(request.locatoreDa, rowDa, colDa);
    Coordinate::toRowCol(request.locatoreA, rowA, colA);

    int rTop = qMax(rowDa, rowA);
    int rBottom = qMin(rowDa, rowA);
    int cLeft = qMin(colDa, colA);
    int cRight = qMax(colDa, colA);

    // Determina il numero totale di colonne e righe
    int totalCols = cRight - cLeft + 1;
    int totalRows = rTop - rBottom + 1;

    // Calcola il passo di riduzione per mantenere il numero di celle entro un limite.
    const int maxCells = 250000;
    const int maxAxis = 2000;
    const double totalCells = static_cast<double>(totalCols) * static_cast<double>(totalRows);
    const double scale = (totalCells > maxCells) ? qSqrt(totalCells / maxCells) : 1.0;

    auto calculateStep = [scale](int total) -> int {
        int step = qMax(1, static_cast<int>(qCeil(scale)));
        if (total / step > maxAxis) {
            step = qMax(step, static_cast<int>(qCeil(static_cast<double>(total) / maxAxis)));
        }
        return step;
    };

    const int colStep = calculateStep(totalCols); // passo in latitudine
    const int rowStep = calculateStep(totalRows); // passo in longitudine

    primo = Coordinate::fromRowCol(rBottom, cRight);
    ultimo = Coordinate::fromRowCol(rTop, cLeft);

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
    const int colonne = (rTop - rBottom) / rowStep + 1;   // longitudine, da ovest a est
    const int celle = righe * colonne;
    dati->righe = righe;
    dati->colonne = colonne;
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
                const qint64 base = qint64(rBottom + j * rowStep) * GeoDB::Lato;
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
    if (!m_dati || primoLocatore.isEmpty() || !Coordinate::validaLocatore(locatore))
        return false;
    int lon, lat, lonP, latP, lonU, latU;
    Coordinate::toRowCol(locatore, lon, lat);
    Coordinate::toRowCol(primoLocatore, lonP, latP);
    Coordinate::toRowCol(ultimoLocatore, lonU, latU);
    return lon >= qMin(lonP, lonU) && lon <= qMax(lonP, lonU) && lat >= qMin(latP, latU) && lat <= qMax(latP, latU);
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
    painter.fillRect(rect(), QColor(20, 50, 100));

    float scale = 0.3f;
    QPen outlinePen(QColor(204, 204, 204));
    outlinePen.setWidthF(2.0f);
    painter.setPen(outlinePen);
    painter.setBrush(Qt::NoBrush);

    auto p1 = mapToWidget(-0.2f * scale, 0.5f * scale);
    auto p2 = mapToWidget(0.2f * scale, 0.5f * scale);
    auto p3 = mapToWidget(0.0f * scale, 0.0f * scale);
    auto p4 = mapToWidget(-0.2f * scale, -0.5f * scale);
    auto p5 = mapToWidget(0.2f * scale, -0.5f * scale);

    painter.drawLine(p1, p2);
    painter.drawLine(p1, p3);
    painter.drawLine(p2, p3);
    painter.drawLine(p4, p5);
    painter.drawLine(p4, p3);
    painter.drawLine(p5, p3);

    int elapsed = timer.elapsed();
    float totalTime = 3000.0f;
    float progress = (elapsed % int(totalTime)) / totalTime / 2;

    QColor sandTransparent(255, 204, 51, 77);
    QColor sandOpaque(255, 204, 51, 204);

    QPolygonF topLeft;
    topLeft << mapToWidget(-0.2f * scale, 0.5f * scale)
            << mapToWidget(0.0f * scale, (0.5f - progress) * scale)
            << mapToWidget(0.0f * scale, 0.0f * scale);

    QPolygonF topRight;
    topRight << mapToWidget(0.0f * scale, (0.5f - progress) * scale)
             << mapToWidget(0.2f * scale, 0.5f * scale)
             << mapToWidget(0.0f * scale, 0.0f * scale);

    QPolygonF bottom;
    bottom << mapToWidget(-0.2f * scale, -0.5f * scale)
           << mapToWidget(0.2f * scale, -0.5f * scale)
           << mapToWidget(0.0f * scale, (-0.5f + progress) * scale);

    painter.setPen(Qt::NoPen);
    painter.setBrush(sandOpaque);
    painter.drawPolygon(topLeft);
    painter.drawPolygon(topRight);
    painter.setBrush(sandTransparent);
    painter.drawPolygon(bottom);

    painter.restore();
}

QPointF Mappa::mapToWidget(float xNorm, float yNorm) const {
    float x = (xNorm + 1.0f) * 0.5f * width();
    float y = (1.0f - (yNorm + 1.0f) * 0.5f) * height();
    return QPointF(x, y);
}

QString Mappa::calcolaLocatoreMouse(QMouseEvent *event) {
    QPointF pos = event->position();
    float mouseX = (2.0f * pos.x() / this->width()) - 1.0f;
    float mouseY = 1.0f - (2.0f * pos.y() / this->height());

    int xprimo, yprimo, xultimo, yultimo, xdiviso, ydiviso;
    Coordinate::toRowCol(primoLocatore, xprimo, yprimo);
    Coordinate::toRowCol(ultimoLocatore, xultimo, yultimo);

    xdiviso = xultimo - xprimo + 1;
    ydiviso = yprimo - yultimo + 1;

    if(xdiviso == 0)
        xdiviso = 1;

    if(ydiviso == 0)
        ydiviso = 1;

    float col = (mouseX + 1.0f) / 2 * xdiviso;
    float row = (mouseY + 1.0f) / 2 * ydiviso;

    //qDebug() << xprimo << yprimo << xultimo << yultimo << col << row << cellWidth << cellHeight << primoLocatore << ultimoLocatore << mouseX << mouseY << Coordinate::fromRowCol(xprimo + col, yultimo + row);

    return Coordinate::fromRowCol(xprimo + col, yultimo + row);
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
    int x1, y1, x2, y2;
    x1 = colonnePerRiga;
    y1 = righePerColonna;
    x2 = 0;
    y2 = 0;

    for(int i = 0; i < linee->count(); i++) {
        int xora, yora;
        Coordinate::toRowCol(linee->at(i).locatore_da, xora, yora);
        if(xora < x1)
            x1 = xora;
        if(yora < y1)
            y1 = yora;
        if(xora > x2)
            x2 = xora;
        if(yora > y2)
            y2 = yora;
        Coordinate::toRowCol(linee->at(i).locatore_a, xora, yora);
        if(xora < x1)
            x1 = xora;
        if(yora < y1)
            y1 = yora;
        if(xora > x2)
            x2 = xora;
        if(yora > y2)
            y2 = yora;
    }

    QString loc1 = Coordinate::fromRowCol(x1, y1);
    QString loc2 = Coordinate::fromRowCol(x2, y2);

    int offset = 50;

    setMatrice(Coordinate::calcolaCoordinate(loc1, -offset, -offset), Coordinate::calcolaCoordinate(loc2, offset, offset));
}

QPair<float, float> Mappa::bezier(float t, const QVector<QPair<float, float>>& controlPoints) {
    int n = controlPoints.size() - 1; // Grado della curva
    float x = 0.0f;
    float y = 0.0f;

    for (int i = 0; i <= n; ++i) {
        float binomial = tgamma(n + 1) / (tgamma(i + 1) * tgamma(n - i + 1)); // Coefficiente binomiale
        float coefficient = binomial * std::pow(1 - t, n - i) * std::pow(t, i);
        x += coefficient * controlPoints[i].first;
        y += coefficient * controlPoints[i].second;
    }

    return qMakePair(x, y);
}

void Mappa::drawPin(QPainter &painter, float x, float y) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    QPointF base = mapToWidget(x, y);

    float triangleSize = 0.05f;
    float borderWidth = 2.0f;

    QPointF left = mapToWidget(x - triangleSize / 4, y + triangleSize);
    QPointF right = mapToWidget(x + triangleSize / 4, y + triangleSize);
    QPointF mid = mapToWidget(x, y + triangleSize / 2);

    QPen borderPen(QColor(0, 0, 0, 204));
    borderPen.setWidthF(borderWidth);
    painter.setPen(borderPen);
    painter.setBrush(Qt::NoBrush);
    QPolygonF border;
    border << base << left << mid << right;
    painter.drawPolygon(border);

    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(255, 0, 0, 204));
    QPolygonF tri1;
    tri1 << base << mid << right;
    painter.drawPolygon(tri1);

    painter.setBrush(QColor(255, 0, 0, 128));
    QPolygonF tri2;
    tri2 << base << left << mid;
    painter.drawPolygon(tri2);

    painter.restore();
}

void Mappa::drawLine(QPainter &painter, float x1f, float y1f, float x2f, float y2f) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    QPen pen(QColor(200, 0, 0, 64));
    pen.setWidthF(2.0f);
    painter.setPen(pen);

    float controlX;
    float controlY;
    if (x2f > x1f) {
        controlX = (x1f + x2f) / 2 - std::abs(x2f - x1f) / 4;
        controlY = (y1f + y2f) / 2 + std::abs(y2f - y1f) / 2;
    } else {
        controlX = (x1f + x2f) / 2 + std::abs(x2f - x1f) / 4;
        controlY = (y1f + y2f) / 2 + std::abs(y2f - y1f) / 2;
    }

    QPointF p1 = mapToWidget(x1f, y1f);
    QPointF p2 = mapToWidget(controlX, controlY);
    QPointF p3 = mapToWidget(x2f, y2f);

    QPainterPath path(p1);
    path.quadTo(p2, p3);
    painter.drawPath(path);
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
        case tipoMappa::geografica:
            colori[idx] = calcolaColoreAltitudine(dati.altezza[idx]).rgb();
            break;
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
    const DatiMappa &d = *m_dati;
    const int rows = d.righe;
    const int cols = d.colonne;

    const qreal dpr = devicePixelRatioF();
    const int larghezzaPx = qMax(1, qRound(width() * dpr));
    const int altezzaPx = qMax(1, qRound(height() * dpr));

    m_cache = QImage(larghezzaPx, altezzaPx, QImage::Format_RGB32);
    m_cache.setDevicePixelRatio(dpr);
    m_cache.fill(QColor(108, 210, 231));
    m_cacheTipo = tipomappa;
    m_cacheValida = true;

    const QVector<QRgb> colori = calcolaColori(d, tipomappa);

    // Bordi di ogni cella in pixel reali, calcolati una volta sola.
    QVector<int> xs(cols + 1);
    QVector<int> ys(rows + 1);
    for (int c = 0; c <= cols; c++)
        xs[c] = static_cast<int>(static_cast<qint64>(c) * larghezzaPx / cols);
    for (int r = 0; r <= rows; r++)
        ys[r] = static_cast<int>(static_cast<qint64>(r) * altezzaPx / rows);

    // Riempie le celle direttamente nei pixel: una riga di pixel per riga di celle,
    // poi copiata sulle altre righe di pixel della stessa cella.
    const qsizetype bytesRiga = m_cache.bytesPerLine();
    for (int r = 0; r < rows; r++) {
        const int y0 = ys[r];
        const int y1 = ys[r + 1];
        if (y1 <= y0)
            continue;

        QRgb *linea = reinterpret_cast<QRgb *>(m_cache.scanLine(y0));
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
                std::memcpy(m_cache.scanLine(y), linea, bytesRiga);
        }
    }

    // Griglia leggera e confini dei gruppi, in coordinate logiche come prima.
    const bool griglia = cols <= 110;
    const bool useGroupBorders = (
        tipomappa == tipoMappa::stati ||
        tipomappa == tipoMappa::regioni ||
        tipomappa == tipoMappa::provincie ||
        tipomappa == tipoMappa::comuni
    );

    if (!griglia && !useGroupBorders)
        return;

    const double cellWidth = width() / static_cast<double>(cols);
    const double cellHeight = height() / static_cast<double>(rows);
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

    const int livello = useGroupBorders ? static_cast<int>(tipomappa) - static_cast<int>(tipoMappa::stati) : 0;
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

    QPainter painter(&m_cache);
    painter.setRenderHint(QPainter::Antialiasing, false);

    if (!lineeGriglia.isEmpty()) {
        QPen pen(QColor(0, 0, 0, 13));
        pen.setWidthF(1.0f);
        painter.setPen(pen);
        painter.drawLines(lineeGriglia);
    }

    if (!lineeConfini.isEmpty()) {
        QPen borderPen(QColor(0x80, 0x80, 0x80));
        borderPen.setWidthF(1.0f);
        painter.setPen(borderPen);
        painter.drawLines(lineeConfini);
    }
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

    if(!primoLocatore.isEmpty()) {
        painter.setRenderHint(QPainter::Antialiasing, true);
        int primox, primoy,ultimox, ultimoy, collen, rowlen;
        Coordinate::toRowCol(primoLocatore, primox, primoy);
        Coordinate::toRowCol(ultimoLocatore, ultimox, ultimoy);

        collen = ultimox - primox;
        rowlen = primoy - ultimoy;

        for (const Linee& linea : *linee) {
            int x1, y1, x2, y2;
            float x1f, x2f, y1f, y2f;

            Coordinate::toRowCol(linea.locatore_da, x1, y1);
            Coordinate::toRowCol(linea.locatore_a, x2, y2);

            x1f = static_cast<float>(x1 - primox) / collen;
            y1f = static_cast<float>(y1 - ultimoy) / rowlen;

            x1f = x1f * 2 - 1;
            y1f = y1f * 2 - 1;

            x2f = static_cast<float>(x2 - primox) / collen;
            y2f = static_cast<float>(y2 - ultimoy) / rowlen;

            x2f = x2f * 2 - 1;
            y2f = y2f * 2 - 1;

            drawLine(painter, x1f, y1f, x2f, y2f);

            drawPin(painter, x2f, y2f);

        }
    }
}

void Mappa::reload() {
    // Ricarica la stessa zona (dopo una modifica di colori o celle) senza clessidra.
    if (m_richiestaDa.isEmpty()) {
        m_richiestaDa = primoLocatore;
        m_richiestaA = ultimoLocatore;
    }
    avviaCaricamento(false);
}

bool Mappa::trovaStRePrCo(const Coordinate & dove, const Coordinate & cerca, tipoMappa tipoRicerca) const {
    bool trovato = true;

    if(tipoRicerca == tipoMappa::stati || tipoRicerca == tipoMappa::regioni || tipoRicerca == tipoMappa::provincie || tipoRicerca == tipoMappa::comuni) {
        trovato = trovato && dove.getStato() == cerca.getStato();
        if(tipoRicerca == tipoMappa::regioni || tipoRicerca == tipoMappa::provincie || tipoRicerca == tipoMappa::comuni) {
            trovato = trovato && dove.getRegione() == cerca.getRegione();
            if(tipoRicerca == tipoMappa::provincie || tipoRicerca == tipoMappa::comuni) {
                trovato = trovato && dove.getProvincia() == cerca.getProvincia();
                if(tipoRicerca == tipoMappa::comuni) {
                    trovato = trovato && dove.getComune() == cerca.getComune();
                }
            }
        }
    } else
        return false;

    return trovato;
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
