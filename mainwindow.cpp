#include <QDoubleValidator>
#include <QShortcut>
#include <QFile>
#include <QFutureWatcher>
#include <QProgressDialog>
#include "geoconversione.h"
#include <QSettings>
#include <QCloseEvent>
#include <QStatusBar>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <QTabWidget>
#include <QModelIndex>
#include <QDialog>
#include <QDialogButtonBox>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QApplication>
#include <QPushButton>
#include <QSet>
#include <QVBoxLayout>
#include <QSignalBlocker>
#include <QTimer>
#include <QTimeZone>

#include "ui_mainwindow.h"
#include "mainwindow.h"
#include "adif.h"
#include "edi.h"
#include "locatoripreferiti.h"
#include "nuovolog.h"
#include "miaradio.h"
#include "finestraqsl.h"
#include "mappasrpc.h"
#include "traduttore.h"
#include "informazionisu.h"

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
    , mappaConfig(new Ui::MappaConfig)
    , tx(new Ui::Tx)
{
    preparaDatabaseLocatori();
    geo = new GeoDB("locatori.db", this);
    RFLog = new DatabaseManager("RFLog.db", this);
    nDB = new DatabaseManager("nominativi.db", this);

    creaDBRFLog();

    numeroLog = 0;
    nominativoPrefixSet = false;
    nominativoPaletteSet = false;

    ui->setupUi(this);
    tx->setupUi(ui->tx);
    {
        // Pannello TX scorrevole, per lo stesso motivo del pannello della mappa.
        const int indice = ui->grigliaSinistra->indexOf(ui->tx);
        if (indice >= 0) {
            const int stretch = ui->grigliaSinistra->stretch(indice);
            ui->grigliaSinistra->removeWidget(ui->tx);
            ui->grigliaSinistra->insertWidget(indice, avvolgiInScorrimento(ui->tx), stretch);
        }
    }


    QString formato =
                    "font-weight: bold;\n"
                    "background-color: aliceblue;\n"
        ;


    Nominativo = new SuggestiveLineEdit(this);
    Locatore = new SuggestiveLineEdit(this);
    Progressivo = new SuggestiveLineEdit(this);
    Segnale = new SuggestiveLineEdit(this);
    Frequenza = new SuggestiveLineEdit(this);
    Orario = new SuggestiveLineEdit(this);
    nominativoDefaultPalette = Nominativo->palette();
    nominativoPaletteSet = true;

    Nominativo->setSuggestions(QStringList());
    Segnale->setSuggestions(segnaleSuggerimentiPrincipali());
    Segnale->setPlaceholderText(QStringLiteral("59"));
    Frequenza->setSuggestions(frequenzaSuggerimentiPrincipali());
    Frequenza->setPlaceholderText(tr("MHz, es. 14.250"));
    {
        // F2..F10 scelgono le frequenze della lista dei suggerimenti
        QStringList righe;
        const QStringList lista = frequenzaSuggerimentiPrincipali();
        for (int i = 0; i < lista.size() && i < 9; i++)
            righe << QStringLiteral("F%1: %2").arg(i + 2).arg(lista[i]);
        Frequenza->setToolTip(tr("La frequenza resta impostata tra un QSO e l'altro.\nTasti rapidi:\n") + righe.join('\n'));
    }

    Nominativo->setStyleSheet(formato);
    Locatore->setStyleSheet(formato);
    Progressivo->setStyleSheet(formato);
    Segnale->setStyleSheet(formato);
    Frequenza->setStyleSheet(formato);
    Orario->setStyleSheet(formato);

    ui->grigliaInput->addWidget(Nominativo, 2, 2);
    ui->grigliaInput->addWidget(Locatore, 2, 3);
    ui->grigliaInput->addWidget(Progressivo, 2, 4);
    ui->grigliaInput->addWidget(Segnale, 2, 5);
    ui->grigliaInput->addWidget(Frequenza, 2, 6);
    ui->grigliaInput->addWidget(Orario, 2, 7);

    // Riga di informazioni sotto i campi: duplicati, nominativo già collegato, distanza e azimut.
    infoInput = new QLabel(this);
    infoInput->setTextFormat(Qt::PlainText);
    infoInput->setStyleSheet(QStringLiteral("color: #034; padding: 2px 4px;"));
    infoInput->setMinimumHeight(infoInput->fontMetrics().height() + 6);
    ui->grigliaInput->addWidget(infoInput, 3, 2, 1, 6);

    // Spazio passa al campo successivo, F2..F12 scelgono la frequenza, Ctrl+Z (a campo vuoto) annulla l'ultimo QSO.
    for (QWidget *w : {static_cast<QWidget *>(Nominativo), static_cast<QWidget *>(Locatore),
                       static_cast<QWidget *>(Progressivo), static_cast<QWidget *>(Segnale),
                       static_cast<QWidget *>(Frequenza), static_cast<QWidget *>(Orario)}) {
        w->installEventFilter(this);
    }

    aggiornaStatoCampiInput();

    QFont f = ui->successivo->font();
    f.setPointSizeF(f.pointSizeF() * 1.4);
    ui->successivo->setFont(f);

    QWidget::setTabOrder(Nominativo, Locatore);
    QWidget::setTabOrder(Locatore, Progressivo);
    QWidget::setTabOrder(Progressivo, Segnale);
    QWidget::setTabOrder(Segnale, Frequenza);
    QWidget::setTabOrder(Frequenza, Orario);

    QWidget *mappaConfigW = new QWidget(this);
    mappaConfig->setupUi(mappaConfigW);

    mappa = new Mappa(geo, mappaConfigW, this);

    // F11: schermo intero sì/no
    QShortcut *schermoIntero = new QShortcut(QKeySequence(Qt::Key_F11), this);
    connect(schermoIntero, &QShortcut::activated, this, &MainWindow::alternaSchermoIntero);

    // Dimensione e posizione della finestra come all'ultima chiusura (al primo avvio: massimizzata).
    {
        QSettings impostazioni(QStringLiteral("RFLog"), QStringLiteral("RFLog"));
        const QByteArray geometria = impostazioni.value(QStringLiteral("finestra/geometria")).toByteArray();
        if (geometria.isEmpty() || !restoreGeometry(geometria))
            setWindowState(windowState() | Qt::WindowMaximized);
        restoreState(impostazioni.value(QStringLiteral("finestra/stato")).toByteArray());
    }
    if (!geo->valido()) {
        const QString errore = geo->errore();
        QTimer::singleShot(0, this, [this, errore]() {
            QMessageBox::warning(this, tr("Database dei locatori"), errore);
        });
    }
    ui->grigliaDestra->addWidget(mappa, 10);

    mappa->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    // Pannello di configurazione della mappa in un'area scorrevole: su schermi stretti
    // compare una barra invece di impedire alla finestra di restringersi.
    ui->grigliaDestra->addWidget(avvolgiInScorrimento(mappaConfigW));


    connect(ui->mappaGeografica, &QPushButton::clicked, this, &MainWindow::setGeografica);
    connect(ui->mappaPolitica, &QPushButton::clicked, this, &MainWindow::setPolitica);
    connect(ui->mappaGruppo, &QPushButton::clicked, this, &MainWindow::mappaGruppoSRPC);
    connect(ui->mappaScreenshot, &QPushButton::clicked, this, &MainWindow::mappaScreenshot);

    connect(mappa, &Mappa::mouseLocatore, this, &MainWindow::locatoreDaMappa);
    connect(mappa, &Mappa::mouseLocatoreDPPCLK, this, &MainWindow::locatoreDaMappaDPPCLK);

    connect(Nominativo, &QLineEdit::textEdited, this, &MainWindow::compilaNominativo);
    connect(Nominativo, &QLineEdit::textEdited, this, &MainWindow::aggiornaColoreNominativoDuplicato);
    connect(Nominativo, &QLineEdit::textEdited, this, &MainWindow::aggiornaSuggerimentiNominativo);
    connect(Nominativo, &QLineEdit::textEdited, this, [this]() { confermaDuplicato.clear(); });
    connect(Nominativo, &QLineEdit::textChanged, this, &MainWindow::aggiornaInfoInput);
    connect(Locatore, &QLineEdit::textChanged, this, &MainWindow::aggiornaInfoInput);
    connect(Frequenza, &QLineEdit::textChanged, this, &MainWindow::aggiornaInfoInput);
    connect(tx->locatore, &QLineEdit::textChanged, this, &MainWindow::aggiornaInfoInput);
    connect(tx->trasmissione, &QComboBox::currentTextChanged, this, [this]() {
        aggiornaColoreNominativoDuplicato(Nominativo->text());
        aggiornaInfoInput();
    });
    connect(Nominativo, &SuggestiveLineEdit::suggestionsRequested, this, &MainWindow::aggiornaSuggerimentiNominativo);
    connect(Nominativo, &SuggestiveLineEdit::completionAccepted, this, &MainWindow::caricaLocatoriDaNominativo);
    //connect(Nominativo, &SuggestiveLineEdit::pressTab, this, &MainWindow::catturaTab);
    connect(Nominativo, &QLineEdit::returnPressed, this, &MainWindow::confermaLinea);
    connect(Nominativo, &QLineEdit::returnPressed, this, [this]() {
        caricaLocatoriDaNominativo(Nominativo->text());
    });

    connect(Locatore, &QLineEdit::returnPressed, this, &MainWindow::confermaLinea);
    connect(Segnale, &QLineEdit::returnPressed, this, &MainWindow::confermaLinea);
    connect(Frequenza, &QLineEdit::returnPressed, this, &MainWindow::confermaLinea);
    connect(Frequenza, &SuggestiveLineEdit::completionAccepted, this, [this](const QString &value) {
        const double frequenza = parseFrequencyValue(value);
        if (frequenza > 0) {
            Frequenza->setText(QString::number(frequenza, 'f', 3));
        }
    });
    connect(Orario, &QLineEdit::returnPressed, this, &MainWindow::confermaLinea);


    ui->Tabella->setColumnCount(10);
    updateTableHeaders();

    ui->Tabella->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    ui->Tabella->horizontalHeader()->setStretchLastSection(false);
    ui->Tabella->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    ui->Tabella->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    ui->Tabella->horizontalScrollBar()->setSingleStep(12);
    ui->Tabella->setWordWrap(false);
    ui->Tabella->setAlternatingRowColors(true);
    ui->Tabella->setShowGrid(true);
    ui->Tabella->setGridStyle(Qt::SolidLine);
    ui->Tabella->setSelectionBehavior(QAbstractItemView::SelectRows);
    ui->Tabella->setSelectionMode(QAbstractItemView::SingleSelection);
    ui->Tabella->setEditTriggers(QAbstractItemView::NoEditTriggers);
    ui->Tabella->verticalHeader()->setVisible(true);
    ui->Tabella->verticalHeader()->setDefaultSectionSize(24);
    ui->Tabella->verticalHeader()->setMinimumSectionSize(20);
    ui->Tabella->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    ui->Tabella->setStyleSheet(
        "QTableWidget {"
        "  alternate-background-color: #f7f9fc;"
        "  gridline-color: #d7dee7;"
        "  selection-background-color: #dceeff;"
        "  selection-color: #20262d;"
        "}"
        "QHeaderView::section {"
        "  background-color: #e9eef5;"
        "  border: 1px solid #d7dee7;"
        "  font-weight: 600;"
        "  padding: 4px;"
        "}"
    );
    ui->Tabella->installEventFilter(this);

    mappaConfig->tabWidget->setCurrentIndex(0);

    connect(mappaConfig->locatoreCentraOK, &QPushButton::clicked, this, &MainWindow::centraDaLocatore);
    connect(mappa, &Mappa::matriceDaA, this, &MainWindow::caricaDaA);
    connect(mappaConfig->locatoreCentraDAA, &QPushButton::clicked, this, &MainWindow::centraDAA);
    connect(mappaConfig->locatoreCentraLinee, &QPushButton::clicked, this, &MainWindow::centraLinee);
    connect(mappaConfig->centraGruppo, &QPushButton::clicked, this, &MainWindow::centraGruppo);

    connect(mappaConfig->locatorePresetITA, &QPushButton::clicked, this, &MainWindow::centraPredefinitoITA);
    connect(mappaConfig->locatorePresetMondo, &QPushButton::clicked, this, &MainWindow::centraPredefinitoMondo);
    connect(mappaConfig->locatorePresetEU, &QPushButton::clicked, this, &MainWindow::centraPredefinitoEU);
    connect(mappaConfig->locatorePresetAsia, &QPushButton::clicked, this, &MainWindow::centraPredefinitoAsia);
    connect(mappaConfig->locatorePresetAfrica, &QPushButton::clicked, this, &MainWindow::centraPredefinitoAfrica);
    connect(mappaConfig->locatorePresetNordAmerica, &QPushButton::clicked, this, &MainWindow::centraPredefinitoNordAmerica);
    connect(mappaConfig->locatorePresetSudAmerica, &QPushButton::clicked, this, &MainWindow::centraPredefinitoSudAmerica);
    connect(mappaConfig->locatorePresetOceania, &QPushButton::clicked, this, &MainWindow::centraPredefinitoOceania);

    mappaConfig->locatoreOffsetValue->setText(QString::number(mappaConfig->locatoreOffset->value()));
    connect(mappaConfig->locatoreOffset, &QSlider::valueChanged, [this](int value) {
        mappaConfig->locatoreOffsetValue->setText(QString::number(value));
    });

    connect(tx->altri, &QPushButton::clicked, this, [this]() {
        modificaAltri(altriTx, this);
    });


    mappaConfig->statoDB->addItem(QString());
    mappaConfig->regioneDB->addItem(QString());
    mappaConfig->provinciaDB->addItem(QString());
    mappaConfig->comuneDB->addItem(QString());

    connect(mappaConfig->coloriStatoTXT, &QComboBox::textActivated, this, &MainWindow::caricaColoreStato);
    connect(mappaConfig->coloriRegioneTXT, &QComboBox::textActivated, this, &MainWindow::caricaColoreRegione);
    connect(mappaConfig->coloriProvinciaTXT, &QComboBox::textActivated, this, &MainWindow::caricaColoreProvincia);
    connect(mappaConfig->coloriComuneTXT, &QComboBox::textActivated, this, &MainWindow::caricaColoreComune);

    connect(mappaConfig->coloreStatoOK, &QPushButton::clicked, this, &MainWindow::salvaColoreStato);
    connect(mappaConfig->coloreRegioneOK, &QPushButton::clicked, this, &MainWindow::salvaColoreRegione);
    connect(mappaConfig->coloreProvinciaOK, &QPushButton::clicked, this, &MainWindow::salvaColoreProvincia);
    connect(mappaConfig->coloreComuneOK, &QPushButton::clicked, this, &MainWindow::salvaColoreComune);

    updateColoreStatoItems();

    for(int i = 0; i < 10; i++) {
        mappaConfig->coloreRegione->addItem(QString::number(i));
        mappaConfig->coloreProvincia->addItem(QString::number(i));
        mappaConfig->coloreComune->addItem(QString::number(i));
    }

    const QStringList stati = geo->stati();
    mappaConfig->statoDB->addItems(stati);
    mappaConfig->coloriStatoTXT->addItems(stati);

    if(!stati.isEmpty())
        caricaColoreStato(mappaConfig->coloriStatoTXT->currentText());

    connect(mappaConfig->statoDB, &QComboBox::textActivated, this, &MainWindow::cercaRegione);
    connect(mappaConfig->regioneDB, &QComboBox::textActivated, this, &MainWindow::cercaProvincia);
    connect(mappaConfig->provinciaDB, &QComboBox::textActivated, this, &MainWindow::cercaComune);
    connect(mappaConfig->comuneDB, &QComboBox::textActivated, this, &MainWindow::cercaLocatore);
    connect(mappaConfig->pulisciDB, &QPushButton::clicked, this, &MainWindow::pulisciCerca);
    connect(mappaConfig->locatoreCentraDB, &QPushButton::clicked, this, &MainWindow::confermaCerca);


    connect(mappaConfig->modificaCerca, &QPushButton::clicked, this, &MainWindow::modificaCercaLocatore);
    connect(mappaConfig->modificaStato, &QComboBox::textActivated, this, &MainWindow::modificaCercaRegione);
    connect(mappaConfig->modificaRegione, &QComboBox::textActivated, this, &MainWindow::modificaCercaProvincia);
    connect(mappaConfig->modificaProvincia, &QComboBox::textActivated, this, &MainWindow::modificaCercaComune);
    connect(mappaConfig->modificaOK, &QPushButton::clicked, this, &MainWindow::modificaSalva);

    //menu
    connect(ui->menuApriAdif, &QAction::triggered, this, &MainWindow::menuApriAdif);
    connect(ui->menuApriEdi, &QAction::triggered, this, &MainWindow::menuApriEdi);
    connect(ui->menuEsportaAdifTx, &QAction::triggered, this, &MainWindow::menuEsportaAdifTx);
    connect(ui->menuLocatoriPreferiti, &QAction::triggered, this, &MainWindow::menuLocatoriPreferiti);
    connect(ui->menuIniziaLog, &QAction::triggered, this, &MainWindow::menuIniziaLog);
    connect(ui->menuMieRadio, &QAction::triggered, this, &MainWindow::menuMiaRadio);
    connect(ui->menuQsl, &QAction::triggered, this, &MainWindow::menuQsl);
    connect(ui->menuInformazioniSu, &QAction::triggered, this, &MainWindow::menuInformazioniSu);

    //top widget
    connect(tx->preferitiOK, &QPushButton::clicked, this, &MainWindow::usaLocatorePreferito);
    connect(tx->preferiti, &QTableWidget::doubleClicked, this, &MainWindow::usaLocatorePreferito);
    connect(tx->aggiungi, &QPushButton::clicked, this, &MainWindow::aggiungiNominativo);
    connect(tx->togli, &QPushButton::clicked, this, &MainWindow::eliminaNominativo);
    connect(tx->nominativo, &QComboBox::textActivated, this, &MainWindow::setSelectedNominativoDB);
    connect(ui->Tabella, &QTableWidget::doubleClicked, this, &MainWindow::modificaTxDaTabella);


    QTimer *t = new QTimer(this);
    connect(t, &QTimer::timeout, this, &MainWindow::aggiornaOrario);
    t->start(1000);

    configuraPreferitiTable(tx->preferiti);

    tx->nominativiList->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);

    caricaLocatoriPreferiti();
    caricaMieRadio();
    caricaNominativiDaDb();
    setupLanguageMenu();
    applySystemLanguage();
    centraPredefinitoITA();
}

MainWindow::~MainWindow() {
    // La mappa per prima: ferma e aspetta il thread di caricamento, che usa ancora il
    // database dei locatori (distrutto altrimenti prima di lei, perché creato prima).
    delete mappa;
    mappa = nullptr;
    delete ui;
    delete mappaConfig;
}

void MainWindow::aggiornaStatoCampiInput() {
    const bool logAttivo = (numeroLog > 0);
    Nominativo->setEnabled(logAttivo);
    Progressivo->setEnabled(logAttivo);
    Locatore->setEnabled(logAttivo);
    Segnale->setEnabled(logAttivo);
    Frequenza->setEnabled(logAttivo);
    Orario->setEnabled(logAttivo);
}

double MainWindow::parseFrequencyValue(const QString &text) {
    const QString normalized = text.trimmed().replace(',', '.');
    bool ok = false;
    const double direct = normalized.toDouble(&ok);
    if (ok) {
        return direct;
    }

    static const QRegularExpression freqRegex(R"((\d+(?:\.\d+)?))");
    const QRegularExpressionMatch match = freqRegex.match(normalized);
    if (!match.hasMatch()) {
        return 0.0;
    }

    return match.captured(1).toDouble();
}

QStringList MainWindow::frequenzaSuggerimentiPrincipali() {
    return {
        QStringLiteral("14.250 (20m SSB)") ,
        QStringLiteral("1.840 (160m)") ,
        QStringLiteral("3.760 (80m)") ,
        QStringLiteral("7.074 (40m FT8)") ,
        QStringLiteral("7.120 (40m SSB)") ,
        QStringLiteral("10.136 (30m FT8)") ,
        QStringLiteral("14.074 (20m FT8)") ,
        QStringLiteral("18.100 (17m FT8)") ,
        QStringLiteral("21.074 (15m FT8)") ,
        QStringLiteral("21.300 (15m SSB)") ,
        QStringLiteral("24.915 (12m FT8)") ,
        QStringLiteral("28.074 (10m FT8)") ,
        QStringLiteral("28.500 (10m SSB)") ,
        QStringLiteral("50.313 (6m FT8)") ,
        QStringLiteral("145.500 (2m FM)") ,
        QStringLiteral("433.500 (70cm FM)")
    };
}


QStringList MainWindow::segnaleSuggerimentiPrincipali() {
    return {
        QStringLiteral("59"),
        QStringLiteral("599")
    };
}

QString MainWindow::rstDefaultFromMode(const QString &mode) {
    const QString normalized = mode.trimmed().toUpper();
    if (normalized.contains(QStringLiteral("CW"))) {
        return QStringLiteral("599");
    }

    static const QStringList foniaModes = {
        QStringLiteral("SSB"),
        QStringLiteral("USB"),
        QStringLiteral("LSB"),
        QStringLiteral("FM"),
        QStringLiteral("AM"),
        QStringLiteral("PHONE")
    };
    for (const QString &phoneMode : foniaModes) {
        if (normalized == phoneMode || normalized.contains(phoneMode)) {
            return QStringLiteral("59");
        }
    }

    return QString();
}



void MainWindow::setupLanguageMenu() {
    if (!ui->menuLingua) {
        return;
    }

    languageActionGroup = new QActionGroup(this);
    languageActionGroup->setExclusive(true);

    auto bindAction = [this](QAction *action, const QString &locale) {
        if (!action) {
            return;
        }
        action->setCheckable(true);
        action->setData(locale);
        languageActionGroup->addAction(action);
        connect(action, &QAction::triggered, this, [this, locale]() {
            applyLanguage(locale);
        });
    };

    bindAction(ui->actionLinguaItaliano, QStringLiteral("it_IT"));
    bindAction(ui->actionLinguaInglese, QStringLiteral("en_US"));
    bindAction(ui->actionLinguaSpagnolo, QStringLiteral("es_ES"));
    bindAction(ui->actionLinguaFrancese, QStringLiteral("fr_FR"));
    bindAction(ui->actionLinguaTedesco, QStringLiteral("de_DE"));
}

std::unique_ptr<QTranslator> MainWindow::createAppTranslator(const QString &localeName) {
    const QString baseName = QStringLiteral("RFLog_") + localeName;
    auto translator = std::make_unique<QTranslator>();
    if (translator->load(QStringLiteral(":/i18n/") + baseName)) {
        return translator;
    }

    const QString translationsDir = QCoreApplication::applicationDirPath()
        + QDir::separator()
        + QStringLiteral("i18n");
    if (translator->load(baseName, translationsDir)) {
        return translator;
    }

    auto tsTranslator = std::make_unique<Traduttore>();
    const QString resourceTs = QStringLiteral(":/i18n/") + baseName + QStringLiteral(".ts");
    if (tsTranslator->loadFromTs(resourceTs)) {
        return tsTranslator;
    }

    const QString fileTs = translationsDir + QDir::separator() + baseName + QStringLiteral(".ts");
    if (tsTranslator->loadFromTs(fileTs)) {
        return tsTranslator;
    }

    return nullptr;
}

void MainWindow::applyLanguage(const QString &localeName) {
    QString targetLocale = localeName;
    if (appTranslator) {
        qApp->removeTranslator(appTranslator.get());
        appTranslator.reset();
    }

    if (targetLocale == QLatin1String("it_IT")) {
        currentLocale = targetLocale;
        if (languageActionGroup) {
            for (QAction *action : languageActionGroup->actions()) {
                action->setChecked(action->data().toString() == currentLocale);
            }
        }
        retranslateUi();
        return;
    }

    appTranslator = createAppTranslator(targetLocale);
    if (!appTranslator && targetLocale != QLatin1String("en_US")) {
        targetLocale = QStringLiteral("en_US");
        appTranslator = createAppTranslator(targetLocale);
    }

    if (appTranslator) {
        qApp->installTranslator(appTranslator.get());
    }

    currentLocale = appTranslator ? targetLocale : QStringLiteral("it_IT");
    if (languageActionGroup) {
        for (QAction *action : languageActionGroup->actions()) {
            action->setChecked(action->data().toString() == currentLocale);
        }
    }

    retranslateUi();
}

void MainWindow::applySystemLanguage() {
    const QStringList uiLanguages = QLocale::system().uiLanguages();
    for (const QString &locale : uiLanguages) {
        const QString localeName = QLocale(locale).name();
        if (QLocale(locale).language() == QLocale::Italian) {
            applyLanguage(QStringLiteral("it_IT"));
            return;
        }
        auto translator = createAppTranslator(localeName);
        if (!translator) {
            continue;
        }
        if (appTranslator) {
            qApp->removeTranslator(appTranslator.get());
        }
        appTranslator = std::move(translator);
        qApp->installTranslator(appTranslator.get());
        currentLocale = localeName;
        if (languageActionGroup) {
            for (QAction *action : languageActionGroup->actions()) {
                action->setChecked(action->data().toString() == currentLocale);
            }
        }
        retranslateUi();
        return;
    }

    applyLanguage(QStringLiteral("en_US"));
}

void MainWindow::retranslateUi() {
    ui->retranslateUi(this);
    tx->retranslateUi(ui->tx);
    updateTableHeaders();
    updateColoreStatoItems();
    aggiornaEtichettaSuccessivo();
}

void MainWindow::updateTableHeaders() {
    ui->Tabella->setHorizontalHeaderLabels(
        QStringList() << tr("TX")
                      << tr("RX Locatore")
                      << tr("RX")
                      << tr("Frequenza")
                      << tr("Banda")
                      << tr("Segnale")
                      << tr("TX")
                      << tr("Progressivo")
                      << tr("Data/Ora UTC")
                      << tr("Km")
        );
}

void MainWindow::updateColoreStatoItems() {
    const int currentIndex = mappaConfig->coloreStato->currentIndex();
    QSignalBlocker blocker(mappaConfig->coloreStato);
    mappaConfig->coloreStato->clear();
    mappaConfig->coloreStato->addItem(tr("Grigio"));
    mappaConfig->coloreStato->addItem(tr("Viola"));
    mappaConfig->coloreStato->addItem(tr("Blu"));
    mappaConfig->coloreStato->addItem(tr("Verde"));
    mappaConfig->coloreStato->addItem(tr("Giallo"));
    mappaConfig->coloreStato->addItem(tr("Marrone"));
    mappaConfig->coloreStato->addItem(tr("Arancione"));
    if (mappaConfig->coloreStato->count() > 0) {
        const int boundedIndex = qMin(currentIndex, mappaConfig->coloreStato->count() - 1);
        mappaConfig->coloreStato->setCurrentIndex(qMax(0, boundedIndex));
    }
}

void MainWindow::preparaDatabaseLocatori() {
    // Primo avvio dopo l'aggiornamento: c'è solo il vecchio database, lo si converte una volta.
    const QString nuovo = QStringLiteral("locatori.db");
    const QString vecchio = QStringLiteral("locatori_fine.db");
    if (QFile::exists(nuovo) || !QFile::exists(vecchio))
        return;

    QProgressDialog attesa(tr("Conversione del database dei locatori nel nuovo formato.\n"
                              "Succede solo la prima volta e richiede circa un minuto."),
                           QString(), 0, 0);
    attesa.setWindowTitle(QStringLiteral("RFLog"));
    attesa.setWindowModality(Qt::ApplicationModal);
    attesa.setMinimumDuration(0);
    attesa.show();

    QString rapporto;
    QString errore;
    QFutureWatcher<bool> osservatore;
    QEventLoop attendi;
    connect(&osservatore, &QFutureWatcher<bool>::finished, &attendi, &QEventLoop::quit);
    osservatore.setFuture(QtConcurrent::run([&]() {
        QTextStream log(&rapporto);
        return GeoConversione::converti(vecchio, nuovo, log, &errore);
    }));
    attendi.exec();
    attesa.close();

    QFile fileRapporto(QStringLiteral("conversione_locatori.log"));
    if (fileRapporto.open(QIODevice::WriteOnly | QIODevice::Text))
        fileRapporto.write(rapporto.toUtf8());

    if (!osservatore.result()) {
        QMessageBox::warning(nullptr, tr("Database dei locatori"),
                             tr("Conversione non riuscita: %1").arg(errore));
    }
}

QScrollArea *MainWindow::avvolgiInScorrimento(QWidget *contenuto) {
    QScrollArea *area = new QScrollArea(this);
    area->setWidget(contenuto);
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    area->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    // In altezza resta tutto visibile (più lo spazio di un'eventuale barra orizzontale).
    const int barra = area->style()->pixelMetric(QStyle::PM_ScrollBarExtent);
    area->setMinimumHeight(contenuto->minimumSizeHint().height() + barra + 2);
    area->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    area->setMaximumHeight(contenuto->sizeHint().height() + barra + 2);
    return area;
}

void MainWindow::closeEvent(QCloseEvent *event) {
    QSettings impostazioni(QStringLiteral("RFLog"), QStringLiteral("RFLog"));
    impostazioni.setValue(QStringLiteral("finestra/geometria"), saveGeometry());
    impostazioni.setValue(QStringLiteral("finestra/stato"), saveState());
    QMainWindow::closeEvent(event);
}

void MainWindow::alternaSchermoIntero() {
    if (isFullScreen())
        showNormal();
    else
        showFullScreen();
}



void MainWindow::compilaNominativo(const QString &txt) {
    const QString upper = txt.toUpper();
    if (upper != txt) {
        QSignalBlocker blocker(Nominativo);
        Nominativo->setText(upper);
        Nominativo->setCursorPosition(upper.length());
    }
    aggiornaColoreNominativoDuplicato(upper);
}

bool MainWindow::duplicatoInLista(const QString &chiave) const
{
    for (Qso *qso : qsoList) {
        if (qso && Qso::chiaveDuplicato(qso->nominativoRx, qso->frequenzaRx, qso->trasmissioneTx) == chiave)
            return true;
    }
    return false;
}

QString MainWindow::chiaveDuplicatoCorrente(const QString &nominativo) const
{
    return Qso::chiaveDuplicato(nominativo, frequenzaCorrente(), tx->trasmissione->currentText());
}

double MainWindow::frequenzaCorrente() const
{
    double f = parseFrequencyValue(Frequenza->text());
    if (f <= 0.0 && !qsoList.isEmpty() && qsoList.first())
        f = qsoList.first()->frequenzaRx; // campo vuoto: si usa quella dell'ultimo QSO
    return f;
}

void MainWindow::aggiornaEtichettaSuccessivo() {
    ui->successivo->setText(QString::number(qsoList.count() + 1));
}

void MainWindow::ricalcolaDuplicatiQso() {
    // Duplicato = stesso nominativo già collegato sulla stessa banda e con lo stesso modo.
    QSet<QString> visti;
    for (int i = qsoList.count() - 1; i >= 0; --i) {
        Qso *qso = qsoList[i];
        if (!qso) {
            continue;
        }

        if (qso->nominativoRx.trimmed().isEmpty()) {
            qso->duplicato = false;
            continue;
        }

        const QString chiave = Qso::chiaveDuplicato(qso->nominativoRx, qso->frequenzaRx, qso->trasmissioneTx);
        qso->duplicato = visti.contains(chiave);
        visti.insert(chiave);
    }
}

void MainWindow::aggiornaColoreNominativoDuplicato(const QString &txt)
{
    if (!nominativoPaletteSet)
        return;

    const QString nominativo = txt.trimmed();
    if (!nominativo.isEmpty() && duplicatoInLista(chiaveDuplicatoCorrente(nominativo))) {
        QPalette palette = Nominativo->palette();
        palette.setColor(QPalette::Text, Qt::red);
        Nominativo->setPalette(palette);
    } else {
        Nominativo->setPalette(nominativoDefaultPalette);
    }
}

void MainWindow::usaLocatorePreferito() {
    usaLocatorePreferitoTx(tx);
}

void MainWindow::aggiornaSuggerimentiNominativo(const QString &txt) {
    const QString prefix = txt.trimmed().toUpper();
    if (nominativoPrefixSet && prefix == lastNominativoPrefix)
        return;

    lastNominativoPrefix = prefix;
    nominativoPrefixSet = true;

    QSqlQuery *q = nDB->getQueryBind();
    if (prefix.isEmpty()) {
        q->prepare("select nominativo from nominativi order by nominativo limit 50");
    } else {
        // Intervallo [prefisso, prefisso + carattere massimo) invece di LIKE: LIKE in SQLite non usa
        // l'indice della chiave primaria e scorre tutta la tabella. I nominativi sono tutti maiuscoli.
        q->prepare("select nominativo from nominativi where nominativo >= :da and nominativo < :a order by nominativo limit 50");
        q->bindValue(":da", prefix);
        q->bindValue(":a", prefix + QChar(0xFFFD));
    }

    DBResult *res = nDB->executeQuery(q);
    QStringList suggestions;
    if (res->hasRows()) {
        suggestions.reserve(res->tabella.size());
        for (int i = 0; i < res->tabella.size(); i++) {
            suggestions << res->tabella[i][0];
        }
    }
    delete res;
    delete q;

    Nominativo->setSuggestions(suggestions);
}

void MainWindow::caricaLocatoriDaNominativo(const QString &nominativo) {
    const QString nome = nominativo.trimmed().toUpper();
    if (nome.isEmpty()) {
        Locatore->setSuggestions(QStringList());
        return;
    }

    QSqlQuery *q = nDB->getQueryBind();
    // Solo locatori validi: nel db ci sono anche voci vuote o rovinate ("JO33\t<", "SS00AA").
    q->prepare("select locatore from nominativi where nominativo = :nominativo and locatore glob '[A-R][A-R][0-9][0-9][A-X][A-X]' order by locatore");
    q->bindValue(":nominativo", nome);
    DBResult *res = nDB->executeQuery(q);
    QStringList locatori;
    if (res->hasRows()) {
        locatori.reserve(res->tabella.size());
        for (int i = 0; i < res->tabella.size(); i++) {
            locatori << res->tabella[i][0];
        }
    }
    delete res;
    delete q;

    Locatore->setSuggestions(locatori);
    if (!locatori.isEmpty()) {
        Locatore->setText(locatori.first());
        Locatore->setCursorPosition(Locatore->text().length());
    }
}

void MainWindow::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape) {
        svuotaLineEdit();
    }

    // Comportamento normale per altri tasti
    QWidget::keyPressEvent(event);
}

void MainWindow::setPolitica() {
    mappa->setTipoMappa(Mappa::tipoMappa::polica);
}

void MainWindow::setGeografica() {
    mappa->setTipoMappa(Mappa::tipoMappa::geografica);
}

void MainWindow::mappaScreenshot() {
    // La zona mostrata ridisegnata ad alta risoluzione, non i pixel dello schermo.
    statusBar()->showMessage(tr("Preparazione dello screenshot ad alta risoluzione…"));
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QImage screenshot = mappa->screenshotAltaRisoluzione();
    QApplication::restoreOverrideCursor();
    if (screenshot.isNull())
        screenshot = mappa->grab().toImage(); // mappa non ancora caricata

    QGuiApplication::clipboard()->setImage(screenshot);
    statusBar()->showMessage(tr("Screenshot della mappa (%1 × %2 pixel) copiato negli appunti")
                                 .arg(screenshot.width()).arg(screenshot.height()), 8000);
}

/*
void MainWindow::catturaTab() {
    qDebug() << Nominativo->text();
}
*/

void MainWindow::svuotaLineEdit() {
    // La frequenza non si cancella: di solito resta la stessa per molti QSO di fila.
    QString q;
    Nominativo->setText(q);
    aggiornaColoreNominativoDuplicato(q);
    Progressivo->setText(q);
    Locatore->setText(q);
    Segnale->setText(q);
    Orario->setText(q);
    confermaDuplicato.clear();
    aggiornaInfoInput();
}

void MainWindow::confermaLinea() {
    const QString nominativoText = Nominativo->text().trimmed().toUpper();
    if (nominativoText.isEmpty()) {
        return;
    }

    // Locatore: vuoto va bene, sbagliato no (non comparirebbe sulla mappa).
    const QString locatoreText = Locatore->text().trimmed().toUpper();
    if (!locatoreText.isEmpty() && !Coordinate::validaLocatore(locatoreText)) {
        statusBar()->showMessage(tr("Locatore non valido: %1 (formato AA00AA)").arg(locatoreText), 6000);
        Locatore->setFocus();
        Locatore->selectAll();
        return;
    }

    // Frequenza: mai un valore inventato. Se manca si usa quella dell'ultimo QSO, altrimenti si chiede.
    const double frequenza = frequenzaCorrente();
    if (frequenza <= 0.0) {
        statusBar()->showMessage(tr("Inserisci la frequenza in MHz prima di salvare il QSO (F2..F10 per le più usate)"), 8000);
        Frequenza->setFocus();
        return;
    }

    // Duplicato sulla stessa banda e modo: il primo Invio avvisa, il secondo salva.
    const QString chiave = Qso::chiaveDuplicato(nominativoText, frequenza, tx->trasmissione->currentText());
    const bool duplicato = duplicatoInLista(chiave);
    if (duplicato && confermaDuplicato != chiave) {
        confermaDuplicato = chiave;
        statusBar()->showMessage(tr("%1 è già nel log su %2 m %3: premi di nuovo Invio per salvarlo comunque, Esc per annullare")
                                     .arg(nominativoText, QString::number(Qso::bandaMt(frequenza)), tx->trasmissione->currentText()), 10000);
        aggiornaInfoInput();
        return;
    }

    Qso *qso = new Qso(RFLog, numeroLog);
    qso->nominativoRx = nominativoText;
    qso->operatoreRx = QString();
    qso->progressivoRx = Progressivo->text().trimmed().toUpper();
    qso->locatoreRx = locatoreText;
    qso->segnaleRx = Segnale->text().trimmed().toDouble();
    qso->frequenzaRx = frequenza;
    if (parseFrequencyValue(Frequenza->text()) <= 0.0)
        Frequenza->setText(QString::number(frequenza, 'f', 3));
    qso->duplicato = duplicato;

    aggiornaQsoDaTxDialog(*qso, tx);
    if (qso->segnaleRx <= 0.0) {
        const QString rstDefault = rstDefaultFromMode(qso->trasmissioneTx);
        if (!rstDefault.isEmpty()) {
            qso->segnaleRx = rstDefault.toDouble();
            Segnale->setText(rstDefault);
        }
    }
    qso->altro = altriTx;

    if (qso->nominativoTx.isEmpty()) {
        const QString nominativoTx = tx->nominativo->currentText().trimmed().toUpper();
        const QString operatoreTx = tx->operatore->text().trimmed().toUpper();
        if (!nominativoTx.isEmpty()) {
            Qso::NominativoNome nominativo;
            nominativo.nominativo = nominativoTx;
            nominativo.operatore = operatoreTx;
            qso->nominativoTx.append(nominativo);
        }
    }

    const QString orarioText = Orario->text().trimmed();
    if (orarioText.isEmpty()) {
        const QDateTime currentUtc = QDateTime::currentDateTimeUtc();
        qso->orarioRx = currentUtc;
        Orario->setPlaceholderText(currentUtc.toString("yyyy-MM-dd HH:mm:ss"));
    } else {
        QDateTime parsed = QDateTime::fromString(orarioText, "yyyy-MM-dd HH:mm:ss");
        if (!parsed.isValid()) {
            parsed = QDateTime::fromString(orarioText, Qt::ISODate);
        }
        if (parsed.isValid()) {
            parsed.setTimeZone(QTimeZone::utc());
            qso->orarioRx = parsed;
        } else {
            qso->orarioRx = QDateTime::currentDateTimeUtc();
        }
    }

    qso->insertAggiornaDB();
    qsoList.prepend(qso);
    aggiornaEtichettaSuccessivo();
    // Solo la riga e la linea nuove: niente ricostruzione di tabella e mappa a ogni QSO.
    inserisciInTabella(*qso);
    aggiungiLineaMappa(*qso);

    statusBar()->showMessage(tr("QSO n. %1 salvato: %2 (Ctrl+Z a campo vuoto per annullarlo)")
                                 .arg(qsoList.count()).arg(nominativoText), 6000);

    svuotaLineEdit();
    Nominativo->setFocus();
}

void MainWindow::aggiornaOrario() {
    if(Orario->text().isEmpty()) {
        // Ottieni l'orario GMT attuale
        QString currentDateTimeGMT = QDateTime::currentDateTimeUtc().toString("yyyy-MM-dd HH:mm:ss");
        Orario->setPlaceholderText(currentDateTimeGMT);
    }
}

GeoDB::Info MainWindow::caricaInfoLocatore(const QString & loc) {
    return geo->info(loc.trimmed().toUpper());
}

void MainWindow::locatoreDaMappa(QString loc) {
    QString vuoto;
    const GeoDB::Info info = caricaInfoLocatore(loc);
    mappaConfig->Locatore->setText(loc);
    Coordinate::CqItu cqitu = Coordinate::getCqItu(loc);

    if(cqitu.cq > 0) {
        mappaConfig->cq->setText(QString::number(cqitu.cq));
    } else {
        mappaConfig->cq->setText(vuoto);
    }

    if(cqitu.itu > 0) {
        mappaConfig->itu->setText(QString::number(cqitu.itu));
    } else {
        mappaConfig->itu->setText(vuoto);
    }

    // Le coordinate si ricavano dal locatore: valgono anche per le celle di mare.
    const int cella = GeoDB::idCella(loc);
    if (cella >= 0) {
        const double lonMin = -180.0 + GeoDB::lonCella(cella) / 12.0;
        const double latMin = -90.0 + GeoDB::latCella(cella) / 24.0;
        mappaConfig->lat_min->setText(QString::number(latMin, 'f', 5));
        mappaConfig->lat_max->setText(QString::number(latMin + 1.0 / 24.0, 'f', 5));
        mappaConfig->lon_min->setText(QString::number(lonMin, 'f', 5));
        mappaConfig->lon_max->setText(QString::number(lonMin + 1.0 / 12.0, 'f', 5));
    } else {
        mappaConfig->lat_min->setText(vuoto);
        mappaConfig->lat_max->setText(vuoto);
        mappaConfig->lon_min->setText(vuoto);
        mappaConfig->lon_max->setText(vuoto);
    }

    if(info.presente) {
        mappaConfig->Stato->setText(tr("Stato: ") + info.nomi[0]);
        mappaConfig->Regione->setText(tr("Regione: ") + info.nomi[1]);
        mappaConfig->Provincia->setText(tr("Provincia: ") + info.nomi[2]);
        mappaConfig->Comune->setText(tr("Comune: ") + info.nomi[3]);
        mappaConfig->altezza->setText(info.altezzaValida ? QString::number(info.altezza) : vuoto);
    } else {
        mappaConfig->Stato->setText(vuoto);
        mappaConfig->Regione->setText(vuoto);
        mappaConfig->Provincia->setText(vuoto);
        mappaConfig->Comune->setText(vuoto);
        mappaConfig->altezza->setText(vuoto);
    }

    mappaConfig->locatoreCentra->setText(loc);

    mappaConfig->modificaLocatore->setText(loc);
    modificaCercaLocatore();
}

void MainWindow::impostaModificaDaLivello(const GeoDB::Info &info, int livello) {
    QComboBox *combo[4] = {
        mappaConfig->modificaStato,
        mappaConfig->modificaRegione,
        mappaConfig->modificaProvincia,
        mappaConfig->modificaComune,
    };

    // Riempie le liste dal livello indicato in giù, ognuna in base alle scelte sopra,
    // e seleziona i valori attuali della cella.
    for (int l = livello; l < 4; l++) {
        QStringList voci;
        const QString s = combo[0]->currentText().trimmed();
        const QString r = combo[1]->currentText().trimmed();
        const QString p = combo[2]->currentText().trimmed();
        switch (l) {
        case 0: voci = geo->stati(); break;
        case 1: voci = geo->regioni(s); break;
        case 2: voci = geo->province(s, r); break;
        case 3: voci = geo->comuni(s, r, p); break;
        }
        QSignalBlocker blocco(combo[l]);
        combo[l]->clear();
        combo[l]->addItem(QString());
        combo[l]->addItems(voci);
        if (info.presente && !info.nomi[l].isEmpty())
            combo[l]->setCurrentText(info.nomi[l]);
        else
            combo[l]->setCurrentIndex(0);
    }
}

void MainWindow::modificaCercaLocatore() {
    QString loc = mappaConfig->modificaLocatore->text().trimmed().toUpper();

    const GeoDB::Info info = caricaInfoLocatore(loc);
    if(info.presente && info.altezzaValida) {
        mappaConfig->modificaAltezza->setValue(info.altezza);
    }

    if(Coordinate::validaLocatore(loc)) {
        impostaModificaDaLivello(info, 0);
    }
}

void MainWindow::modificaCercaRegione(const QString & txt) {
    Q_UNUSED(txt);
    if(!mappaConfig->modificaAutoCompleta->isChecked())
        return;

    QString loc = mappaConfig->modificaLocatore->text().trimmed().toUpper();
    if(Coordinate::validaLocatore(loc)) {
        impostaModificaDaLivello(caricaInfoLocatore(loc), 1);
    }
}

void MainWindow::modificaCercaProvincia(const QString & txt) {
    Q_UNUSED(txt);
    if(!mappaConfig->modificaAutoCompleta->isChecked())
        return;

    QString loc = mappaConfig->modificaLocatore->text().trimmed().toUpper();
    if(Coordinate::validaLocatore(loc)) {
        impostaModificaDaLivello(caricaInfoLocatore(loc), 2);
    }
}

void MainWindow::modificaCercaComune(const QString & txt) {
    Q_UNUSED(txt);
    if(!mappaConfig->modificaAutoCompleta->isChecked())
        return;

    QString loc = mappaConfig->modificaLocatore->text().trimmed().toUpper();
    if(Coordinate::validaLocatore(loc)) {
        impostaModificaDaLivello(caricaInfoLocatore(loc), 3);
    }
}

void MainWindow::modificaSalva() {
    QString loc = mappaConfig->modificaLocatore->text().trimmed().toUpper();
    if(Coordinate::validaLocatore(loc)) {
        const QStringList nomi = {
            mappaConfig->modificaStato->currentText().trimmed(),
            mappaConfig->modificaRegione->currentText().trimmed(),
            mappaConfig->modificaProvincia->currentText().trimmed(),
            mappaConfig->modificaComune->currentText().trimmed(),
        };
        if (!geo->salvaCella(loc, nomi, true, qRound(mappaConfig->modificaAltezza->value()))) {
            QMessageBox::warning(this, tr("Errore"), tr("Impossibile salvare il locatore %1.").arg(loc));
            return;
        }
        mappa->reload();
    }
}

void MainWindow::locatoreDaMappaDPPCLK(QString loc) {
    locatoreDaMappa(loc);
    centraDaLocatore();
}

void MainWindow::centraDaLocatore() {
    QString loc = mappaConfig->locatoreCentra->text().trimmed().toUpper();
    if(Coordinate::validaLocatore(loc)) {
        // A est e a ovest la mappa gira: centrando vicino ai 180° si vede l'altra sponda.
        mappa->centraSu(loc, mappaConfig->locatoreOffset->value() / 2);
    }
}

void MainWindow::centraPredefinitoITA() {
    setMatriceConAspect("JM35AA", "JN97MT");
}
void MainWindow::centraPredefinitoMondo() {
    setMatriceConAspect("AC00AA", "RR89PX");
}
void MainWindow::centraPredefinitoEU() {
    setMatriceConAspect("IM32GM", "LQ22IV");
}
void MainWindow::centraPredefinitoAsia() {
    setMatriceConAspect("KJ55JB", "RQ89PX");
}
void MainWindow::centraPredefinitoAfrica() {
    setMatriceConAspect("HM69IF", "LF92KI");
}
void MainWindow::centraPredefinitoNordAmerica() {
    setMatriceConAspect("AQ51EK", "GJ84PJ");
}
void MainWindow::centraPredefinitoSudAmerica() {
    setMatriceConAspect("DK86GR", "HD51UL");
};
void MainWindow::centraPredefinitoOceania() {
    setMatriceConAspect("NK34HS", "RD95AX");
}

void MainWindow::cercaRegione(const QString &txt) {
    if (txt.isEmpty())
        return;

    while (mappaConfig->regioneDB->count() > 1) {
        mappaConfig->regioneDB->removeItem(1);
    }
    while (mappaConfig->provinciaDB->count() > 1) {
        mappaConfig->provinciaDB->removeItem(1);
    }
    while (mappaConfig->comuneDB->count() > 1) {
        mappaConfig->comuneDB->removeItem(1);
    }
    mappaConfig->provinciaDB->setCurrentIndex(0);
    mappaConfig->comuneDB->setCurrentIndex(0);
    mappaConfig->locatoreDB->clear();

    mappaConfig->regioneDB->addItems(geo->regioni(txt));
}

void MainWindow::cercaProvincia(const QString &txt) {
    if (txt.isEmpty())
        return;

    while (mappaConfig->provinciaDB->count() > 1) {
        mappaConfig->provinciaDB->removeItem(1);
    }
    while (mappaConfig->comuneDB->count() > 1) {
        mappaConfig->comuneDB->removeItem(1);
    }
    mappaConfig->comuneDB->setCurrentIndex(0);
    mappaConfig->locatoreDB->clear();

    mappaConfig->provinciaDB->addItems(geo->province(mappaConfig->statoDB->currentText(), txt));
}

void MainWindow::cercaComune(const QString &txt) {
    if (txt.isEmpty())
        return;

    while (mappaConfig->comuneDB->count() > 1) {
        mappaConfig->comuneDB->removeItem(1);
    }
    mappaConfig->locatoreDB->clear();

    mappaConfig->comuneDB->addItems(geo->comuni(mappaConfig->statoDB->currentText(), mappaConfig->regioneDB->currentText(), txt));
}

void MainWindow::cercaLocatore(const QString &txt) {
    if (txt.isEmpty())
        return;

    mappaConfig->locatoreDB->clear();
    mappaConfig->locatoreDB->addItems(geo->locatoriDi({
        mappaConfig->statoDB->currentText(),
        mappaConfig->regioneDB->currentText(),
        mappaConfig->provinciaDB->currentText(),
        txt,
    }));
}

void MainWindow::pulisciCerca() {
    mappaConfig->statoDB->setCurrentIndex(0);
    mappaConfig->regioneDB->setCurrentIndex(0);
    mappaConfig->provinciaDB->setCurrentIndex(0);
    mappaConfig->comuneDB->setCurrentIndex(0);
    mappaConfig->locatoreDB->clear();
}

void MainWindow::confermaCerca() {
    QString loc = mappaConfig->locatoreDB->currentText().trimmed().toUpper();
    if(Coordinate::validaLocatore(loc)) {
        QString lato1, lato2;
        int offset = 20;
        lato1 = Coordinate::calcolaCoordinate(loc, -offset, -offset);
        lato2 = Coordinate::calcolaCoordinate(loc, offset, offset);
        mappa->setMatrice(lato1, lato2);

        mappaConfig->locatoreCentra->setText(loc);
        locatoreDaMappa(loc);
    }
}

void MainWindow::caricaDaA(QString da, QString a) {
    mappaConfig->locatoreDA->setText(da);
    mappaConfig->locatoreA->setText(a);
}

void MainWindow::centraDAA() {
    QString da, a;
    da = mappaConfig->locatoreDA->text().trimmed().toUpper();
    a = mappaConfig->locatoreA->text().trimmed().toUpper();
    if(Coordinate::validaLocatore(da) && Coordinate::validaLocatore(a))
        mappa->setMatrice(da, a);
}

void MainWindow::centraLinee() {
    mappa->adattaMappaLinee();
}

void MainWindow::centraGruppo() {
    if(
        mappa->getTipo() == Mappa::tipoMappa::stati ||
        mappa->getTipo() == Mappa::tipoMappa::regioni ||
        mappa->getTipo() == Mappa::tipoMappa::provincie ||
        mappa->getTipo() == Mappa::tipoMappa::comuni
        ) {
        // Il riquadro di ogni stato è salvato nel database: niente più scansione delle celle.
        QString da, a;
        if (!geo->riquadro({mappa->getStato()}, da, a))
            return;
        mappaConfig->locatoreDA->setText(da);
        mappaConfig->locatoreA->setText(a);

        centraDAA();
    }
}

void MainWindow::caricaColoreStato(const QString & txt) {
    const int colore = geo->colore({txt});
    if (colore < 0)
        return;
    mappaConfig->coloreStato->setCurrentIndex(colore);

    const QStringList regioni = geo->regioni(txt);
    mappaConfig->coloriRegioneTXT->clear();
    mappaConfig->coloriProvinciaTXT->clear();
    mappaConfig->coloriComuneTXT->clear();
    if (!regioni.isEmpty()) {
        mappaConfig->coloriRegioneTXT->addItems(regioni);
        mappaConfig->coloriRegioneTXT->setCurrentIndex(0);
        caricaColoreRegione(regioni.first());
    }
}

void MainWindow::caricaColoreRegione(const QString & txt) {
    const QString stato = mappaConfig->coloriStatoTXT->currentText();
    const int colore = geo->colore({stato, txt});
    if (colore < 0)
        return;
    mappaConfig->coloreRegione->setCurrentIndex(colore);

    const QStringList province = geo->province(stato, txt);
    mappaConfig->coloriProvinciaTXT->clear();
    mappaConfig->coloriComuneTXT->clear();
    if (!province.isEmpty()) {
        mappaConfig->coloriProvinciaTXT->addItems(province);
        mappaConfig->coloriProvinciaTXT->setCurrentIndex(0);
        caricaColoreProvincia(province.first());
    }
}

void MainWindow::caricaColoreProvincia(const QString & txt) {
    const QString stato = mappaConfig->coloriStatoTXT->currentText();
    const QString regione = mappaConfig->coloriRegioneTXT->currentText();
    const int colore = geo->colore({stato, regione, txt});
    if (colore < 0)
        return;
    mappaConfig->coloreProvincia->setCurrentIndex(colore);

    const QStringList comuni = geo->comuni(stato, regione, txt);
    mappaConfig->coloriComuneTXT->clear();
    if (!comuni.isEmpty()) {
        mappaConfig->coloriComuneTXT->addItems(comuni);
        mappaConfig->coloriComuneTXT->setCurrentIndex(0);
        caricaColoreComune(comuni.first());
    }
}

void MainWindow::caricaColoreComune(const QString & txt) {
    const int colore = geo->colore({
        mappaConfig->coloriStatoTXT->currentText(),
        mappaConfig->coloriRegioneTXT->currentText(),
        mappaConfig->coloriProvinciaTXT->currentText(),
        txt,
    });
    if (colore >= 0)
        mappaConfig->coloreComune->setCurrentIndex(colore);
}

void MainWindow::salvaColoreStato() {
    if (geo->setColore({mappaConfig->coloriStatoTXT->currentText().trimmed()},
                       mappaConfig->coloreStato->currentIndex()))
        mappa->reload();
}

void MainWindow::salvaColoreRegione() {
    if (geo->setColore({mappaConfig->coloriStatoTXT->currentText().trimmed(),
                        mappaConfig->coloriRegioneTXT->currentText().trimmed()},
                       mappaConfig->coloreRegione->currentIndex()))
        mappa->reload();
}

void MainWindow::salvaColoreProvincia() {
    if (geo->setColore({mappaConfig->coloriStatoTXT->currentText().trimmed(),
                        mappaConfig->coloriRegioneTXT->currentText().trimmed(),
                        mappaConfig->coloriProvinciaTXT->currentText().trimmed()},
                       mappaConfig->coloreProvincia->currentIndex()))
        mappa->reload();
}

void MainWindow::salvaColoreComune() {
    if (geo->setColore({mappaConfig->coloriStatoTXT->currentText().trimmed(),
                        mappaConfig->coloriRegioneTXT->currentText().trimmed(),
                        mappaConfig->coloriProvinciaTXT->currentText().trimmed(),
                        mappaConfig->coloriComuneTXT->currentText().trimmed()},
                       mappaConfig->coloreComune->currentIndex()))
        mappa->reload();
}

void MainWindow::menuApriAdif() {
    if (numeroLog <= 0) {
        QMessageBox::warning(this, tr("Log non attivo"), tr("Prima di importare un ADIF devi iniziare o aprire un log."));
        return;
    }
    // Imposta il filtro per mostrare solo i file .ADF
    QString filter = "ADIF files (*.adf *.adi)";
    // Apre il dialogo di selezione file, impostando la directory iniziale su quella di default dell'utente
    QString filePath = QFileDialog::getOpenFileName(this, "Seleziona File ADIF", QDir::homePath(), filter);

    // Controlla se il percorso del file è vuoto (l'utente ha chiuso il dialogo senza scegliere un file)
    if (filePath.isEmpty()) {
        return; // Termina la funzione se nessun file è stato selezionato
    }

    Adif ad;
    Adif::parseAdif(filePath, ad);


    if(numeroLog > 0) {
        const auto& contatti = ad.getContatti();
        for(int i = 0; i < contatti.count(); i++) {
            Qso *qso = new Qso(RFLog, numeroLog);
            qso->insertDaAdif(contatti[i]);
            qsoList.push_back(qso);

            if(qso->locatoreRx.isEmpty()) {
                QSqlQuery *q = nDB->getQueryBind();
                q->prepare("select locatore from nominativi where nominativo = :nominativo and locatore glob '[A-R][A-R][0-9][0-9][A-X][A-X]'");
                q->bindValue(":nominativo", qso->nominativoRx);
                DBResult *res = nDB->executeQuery(q);
                if(res->hasRows()) {
                    qso->locatoreRx = res->getCella(0).toUpper();
                    qso->insertAggiornaDB();
                }
                delete res;
                delete q;
            }
        }

        Qso::sort(qsoList);
        ricalcolaDuplicatiQso();
        aggiornaEtichettaSuccessivo();
        aggiornaTabella();
        updateMappaLocatori();
    }
}

void MainWindow::menuApriEdi() {
    if (numeroLog <= 0) {
        QMessageBox::warning(this, tr("Log non attivo"), tr("Prima di importare un EDI devi iniziare o aprire un log."));
        return;
    }

    QString filter = "EDI files (*.edi)";
    QString filePath = QFileDialog::getOpenFileName(this, "Seleziona File EDI", QDir::homePath(), filter);
    if (filePath.isEmpty()) {
        return;
    }

    Edi edi;
    if (!Edi::parseEdi(filePath, edi)) {
        QMessageBox::warning(this, tr("File non valido"), tr("Impossibile leggere il file EDI selezionato."));
        return;
    }

    const auto& contatti = edi.getContatti();
    const auto& header = edi.getIntestazione();
    for (int i = 0; i < contatti.count(); i++) {
        Qso *qso = new Qso(RFLog, numeroLog);
        qso->insertDaEdi(header, contatti[i]);
        qsoList.push_back(qso);

        if (qso->locatoreRx.isEmpty()) {
            QSqlQuery *q = nDB->getQueryBind();
            q->prepare("select locatore from nominativi where nominativo = :nominativo and locatore glob '[A-R][A-R][0-9][0-9][A-X][A-X]'");
            q->bindValue(":nominativo", qso->nominativoRx);
            DBResult *res = nDB->executeQuery(q);
            if (res->hasRows()) {
                qso->locatoreRx = res->getCella(0).toUpper();
                qso->insertAggiornaDB();
            }
            delete res;
            delete q;
        }
    }

    Qso::sort(qsoList);
    ricalcolaDuplicatiQso();
    aggiornaEtichettaSuccessivo();
    aggiornaTabella();
    updateMappaLocatori();
}

void MainWindow::menuEsportaAdifTx() {
    if (numeroLog <= 0 || qsoList.isEmpty()) {
        if (numeroLog <= 0) {
            QMessageBox::warning(this, tr("Log non attivo"), tr("Prima di esportare devi iniziare o aprire un log."));
        }
        return;
    }

    QString nomeLog;
    QSqlQuery *q = RFLog->getQueryBind();
    q->prepare("select nome from log where id = :id");
    q->bindValue(":id", numeroLog);
    DBResult *res = RFLog->executeQuery(q);
    if (res->hasRows()) {
        nomeLog = res->getCella(0).trimmed();
    }
    delete res;
    delete q;

    const QString directoryPath = QFileDialog::getExistingDirectory(
        this,
        tr("Seleziona cartella per export ADIF"),
        QDir::homePath()
        );
    if (directoryPath.isEmpty()) {
        return;
    }

    Adif::exportTxAdif(directoryPath, nomeLog, qsoList);
}


void MainWindow::updateMappaLocatori() {
    mappa->delAllLinee(false);
    for(int i = 0; i < qsoList.count(); i++)
        mappa->addLinea(qsoList[i]->getLinea(), false);
    if(qsoList.count() > 0)
        mappa->adattaMappaLinee();
    else
        centraPredefinitoITA();
}

void MainWindow::menuMiaRadio() {
    MiaRadio mr(RFLog, this);
    mr.exec();
    caricaMieRadio();
}

void MainWindow::menuLocatoriPreferiti() {
    LocatoriPreferiti lp(RFLog, this);
    lp.exec();
    caricaLocatoriPreferiti();
}

void MainWindow::menuIniziaLog() {
    NuovoLog nl(RFLog, this);
    nl.exec();
    int n = nl.getLogSelezionato();
    if(n > 0) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        numeroLog = n;
        aggiornaStatoCampiInput();
        for(int i = 0; i < qsoList.count(); i++) {
            delete qsoList[i];
        }
        qsoList.clear();
        aggiornaEtichettaSuccessivo();

        auto listaId = Qso::getListaQso(RFLog, numeroLog);

        Qso *qsoAttingi = nullptr;

        for(int i = 0; i < listaId.count(); i++) {
            Qso *qso = new Qso(RFLog, numeroLog, listaId[i]);
            qsoList.push_back(qso);
            if(qsoAttingi == nullptr)
                qsoAttingi = qso;
        }

        ricalcolaDuplicatiQso();
        aggiornaEtichettaSuccessivo();

        if(qsoAttingi != nullptr) {
            tx->locatore->setText(qsoAttingi->locatoreTx);
            tx->radio->setCurrentText(qsoAttingi->radioTx);
            tx->potenza->setValue(qsoAttingi->potenzaTx);
            tx->trasmissione->setCurrentText(qsoAttingi->trasmissioneTx);
            tx->qsl->setCheckState(qsoAttingi->qsl ? Qt::CheckState::Checked : Qt::CheckState::Unchecked);
            tx->nominativiList->setRowCount(0);
            for(int i = 0; i < qsoAttingi->nominativoTx.count(); i++) {
                int rowCount = tx->nominativiList->rowCount();

                // Aggiungi una nuova riga
                tx->nominativiList->insertRow(rowCount);

                // Crea gli elementi per la nuova riga
                QTableWidgetItem *nomItem = new QTableWidgetItem(qsoAttingi->nominativoTx[i].nominativo);
                QTableWidgetItem *opItem = new QTableWidgetItem(qsoAttingi->nominativoTx[i].operatore);

                // Imposta gli elementi nella nuova riga
                tx->nominativiList->setItem(rowCount, 0, nomItem);
                tx->nominativiList->setItem(rowCount, 1, opItem);
            }
            altriTx = qsoAttingi->altro;
        } else {
            altriTx.clear();
        }

        updateMappaLocatori();
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);

        QSqlQuery *q = RFLog->getQueryBind();
        q->prepare("select nome from log where id = :id");
        q->bindValue(":id", numeroLog);
        DBResult *res = RFLog->executeQuery(q);

        QString css = R"(
font-weight: bold;
background-color: #cff;
color: darkblue;
)";
        ui->attualeLog->setStyleSheet(css);
        ui->attualeLog->setText(tr("Stai lavorando con il log:") + " " + res->getCella(0).toUpper());

        delete q;
        delete res;

        aggiornaTabella();
        QApplication::restoreOverrideCursor();
    }
}

void MainWindow::caricaLocatoriPreferiti() {
    caricaLocatoriPreferitiTx(tx);
}

void MainWindow::caricaLocatoriPreferitiTx(Ui::Tx *txUi) {
    if (!txUi) {
        return;
    }

    configuraPreferitiTable(txUi->preferiti);

    DBResult *res = RFLog->executeQuery("select locatore, nome from locatoripreferiti order by nome");
    txUi->preferiti->setRowCount(res->getRigheCount());
    for (int i = 0; i < res->getRigheCount(); i++) {
        QTableWidgetItem *locItem = new QTableWidgetItem(res->getCella(i, 0));
        QTableWidgetItem *nomeItem = new QTableWidgetItem(res->getCella(i, 1));
        txUi->preferiti->setItem(i, 0, locItem);
        txUi->preferiti->setItem(i, 1, nomeItem);
    }
    delete res;
}

void MainWindow::caricaMieRadio() {
    DBResult *res = RFLog->executeQuery("select nome from radio order by nome");
    tx->radio->clear();
    for(int i = 0; i < res->getRigheCount(); i++) {
        tx->radio->addItem(res->getCella(i, 0));
    }
    delete res;
}

void MainWindow::caricaNominativiDaDb() {
    DBResult *res = RFLog->executeQuery("select nominativo, count(nominativo) as conta from qsoNominativi nominativo group by nominativo order by conta desc, nominativo");
    tx->nominativo->clear();
    for(int i = 0; i < res->getRigheCount(); i++) {
        tx->nominativo->addItem(res->getCella(i, 0));
    }
    delete res;

    if (tx->nominativo->count() > 0)
        setSelectedNominativoDB(tx->nominativo->currentText());
}

void MainWindow::usaLocatorePreferitoTx(Ui::Tx *txUi) {
    if (!txUi) {
        return;
    }

    int selectedRow = txUi->preferiti->currentRow();
    if (selectedRow != -1) {
        txUi->locatore->setText(txUi->preferiti->item(selectedRow, 0)->text());
    }
}


void MainWindow::menuQsl() {
    if (numeroLog <= 0) {
        QMessageBox::warning(this, tr("Log non attivo"), tr("Prima di consultare i QSL devi iniziare o aprire un log."));
        return;
    }

    FinestraQSL finestra(qsoList, this);
    finestra.exec();
}

void MainWindow::menuInformazioniSu() {
    InformazioniSu dialog(this);
    dialog.exec();
}


void MainWindow::mappaGruppoSRPC() {
    MappaSRPC d(geo, mappa->getStato(), this);

    d.exec();

    if(d.getApplica()) {
        mappa->setStato(d.getStato());
        mappa->setTipoMappa(d.getTipo(), false);
        centraGruppo();
    }
}

void MainWindow::aggiungiNominativo() {
    QString nominativo = tx->nominativo->currentText().trimmed().toUpper();
    QString operatore = tx->operatore->text().trimmed().toUpper();

    if (!nominativo.isEmpty()) {
        // Controlla se il nominativo è già presente nella prima colonna
        bool duplicato = false;
        for (int row = 0; row < tx->nominativiList->rowCount(); ++row) {
            QTableWidgetItem *item = tx->nominativiList->item(row, 0);
            if (item && item->text() == nominativo) {
                duplicato = true;
                break;
            }
        }

        if (!duplicato) {
            // Ottieni il numero di righe esistenti
            int rowCount = tx->nominativiList->rowCount();

            // Aggiungi una nuova riga
            tx->nominativiList->insertRow(rowCount);

            // Crea gli elementi per la nuova riga
            QTableWidgetItem *nomItem = new QTableWidgetItem(nominativo);
            QTableWidgetItem *opItem = new QTableWidgetItem(operatore);

            // Imposta gli elementi nella nuova riga
            tx->nominativiList->setItem(rowCount, 0, nomItem);
            tx->nominativiList->setItem(rowCount, 1, opItem);

            aggiungiNominativoCombo(tx->nominativo, nominativo);
        }
    }
}


void MainWindow::eliminaNominativo() {
    // Ottieni l'indice della riga selezionata
    int selectedRow = tx->nominativiList->currentRow();

    // Verifica se una riga è selezionata
    if (selectedRow != -1) {
        // Rimuovi la riga selezionata
        tx->nominativiList->removeRow(selectedRow);
    }
}

void MainWindow::setSelectedNominativoDB(const QString & txt) {
    QSqlQuery *q = RFLog->getQueryBind();
    q->prepare("select operatore from qsoNominativi where nominativo = :nominativo and operatore is not null and operatore <> '' order by operatore limit 1");
    q->bindValue(":nominativo", txt);
    DBResult *res = RFLog->executeQuery(q);
    tx->operatore->setText(res->getCella(0));
    delete q;
    delete res;
}

void MainWindow::modificaTxDaTabella(const QModelIndex &index) {
    if (!index.isValid() /*|| (index.column() < 2 || index.column() > 7)*/) {
        return;
    }

    int row = index.row();
    if (row < 0 || row >= qsoList.count()) {
        return;
    }

    Qso *qso = qsoList[row];
    if (!qso) {
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Modifica TX dettagli"));
    QVBoxLayout *layout = new QVBoxLayout(&dialog);

    QWidget *txWidget = new QWidget(&dialog);
    Ui::Tx *txUi = new Ui::Tx;
    txUi->setupUi(txWidget);
    layout->addWidget(txWidget);

    QGroupBox *rxGroup = new QGroupBox(tr("RX"), &dialog);
    QFormLayout *rxLayout = new QFormLayout(rxGroup);
    QLineEdit *locatoreEdit = new QLineEdit(rxGroup);
    QLineEdit *progressivoEdit = new QLineEdit(rxGroup);
    QLineEdit *nominativoEdit = new QLineEdit(rxGroup);
    QLineEdit *segnaleEdit = new QLineEdit(rxGroup);
    QLineEdit *frequenzaEdit = new QLineEdit(rxGroup);
    QLineEdit *orarioEdit = new QLineEdit(rxGroup);
    segnaleEdit->setValidator(new QDoubleValidator(0, 9999, 2, segnaleEdit));
    frequenzaEdit->setValidator(new QDoubleValidator(0, 1000000, 6, frequenzaEdit));
    orarioEdit->setPlaceholderText(tr("yyyy-MM-dd HH:mm:ss"));
    rxLayout->addRow(tr("Nominativo RX"), nominativoEdit);
    rxLayout->addRow(tr("Locatore RX"), locatoreEdit);
    rxLayout->addRow(tr("Progressivo"), progressivoEdit);
    rxLayout->addRow(tr("Segnale RX"), segnaleEdit);
    rxLayout->addRow(tr("Frequenza RX"), frequenzaEdit);
    rxLayout->addRow(tr("Orario RX (UTC)"), orarioEdit);
    layout->addWidget(rxGroup);

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Save)->setText(tr("Salva"));
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("Annulla"));
    layout->addWidget(buttons);

    for (int i = 0; i < tx->radio->count(); ++i) {
        txUi->radio->addItem(tx->radio->itemText(i));
    }
    for (int i = 0; i < tx->nominativo->count(); ++i) {
        txUi->nominativo->addItem(tx->nominativo->itemText(i));
    }

    configuraPreferitiTable(txUi->preferiti);
    caricaLocatoriPreferitiTx(txUi);

    popolaTxDialog(txUi, *qso);
    locatoreEdit->setText(qso->locatoreRx);
    progressivoEdit->setText(qso->progressivoRx);
    nominativoEdit->setText(qso->nominativoRx);
    segnaleEdit->setText(QString::number(qso->segnaleRx));
    frequenzaEdit->setText(QString::number(qso->frequenzaRx));
    orarioEdit->setText(qso->orarioRx.toUTC().toString("yyyy-MM-dd HH:mm:ss"));

    QVector<Qso::AltriParametri> altroTemp = qso->altro;

    connect(txUi->preferitiOK, &QPushButton::clicked, this, [this, txUi]() {
        usaLocatorePreferitoTx(txUi);
    });
    connect(txUi->preferiti, &QTableWidget::doubleClicked, this, [this, txUi]() {
        usaLocatorePreferitoTx(txUi);
    });
    connect(txUi->aggiungi, &QPushButton::clicked, this, [this, txUi]() {
        aggiungiNominativoTx(txUi);
    });
    connect(txUi->togli, &QPushButton::clicked, this, [this, txUi]() {
        eliminaNominativoTx(txUi);
    });
    connect(txUi->nominativo, &QComboBox::textActivated, this, [this, txUi](const QString &txt) {
        setSelectedNominativoDBTx(txt, txUi);
    });
    connect(txUi->altri, &QPushButton::clicked, this, [this, &altroTemp, &dialog]() {
        modificaAltri(altroTemp, &dialog);
    });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() == QDialog::Accepted) {
        aggiornaQsoDaTxDialog(*qso, txUi);
        qso->altro = altroTemp;
        qso->locatoreRx = locatoreEdit->text().trimmed().toUpper();
        qso->progressivoRx = progressivoEdit->text().trimmed().toUpper();
        qso->nominativoRx = nominativoEdit->text().trimmed().toUpper();
        qso->segnaleRx = segnaleEdit->text().trimmed().toDouble();
        if (qso->segnaleRx <= 0.0) {
            const QString rstDefault = rstDefaultFromMode(qso->trasmissioneTx);
            if (!rstDefault.isEmpty()) {
                qso->segnaleRx = rstDefault.toDouble();
                segnaleEdit->setText(rstDefault);
            }
        }
        // Frequenza vuota o illeggibile: resta quella che il QSO aveva già.
        const double nuovaFrequenza = parseFrequencyValue(frequenzaEdit->text());
        if (nuovaFrequenza > 0.0)
            qso->frequenzaRx = nuovaFrequenza;
        else
            frequenzaEdit->setText(QString::number(qso->frequenzaRx, 'f', 3));

        const QString orarioText = orarioEdit->text().trimmed();
        if (!orarioText.isEmpty()) {
            QDateTime parsed = QDateTime::fromString(orarioText, "yyyy-MM-dd HH:mm:ss");
            if (!parsed.isValid()) {
                parsed = QDateTime::fromString(orarioText, Qt::ISODate);
            }
            if (parsed.isValid()) {
                parsed.setTimeZone(QTimeZone::utc());
                qso->orarioRx = parsed;
            }
        }

        qso->insertAggiornaDB();
        ricalcolaDuplicatiQso();
        aggiornaEtichettaSuccessivo();
        aggiornaTabella();
        updateMappaLocatori();
    }

    delete txUi;
}

void MainWindow::popolaTxDialog(Ui::Tx *txUi, const Qso &qso) {
    if (!txUi) {
        return;
    }

    txUi->locatore->setText(qso.locatoreTx);
    txUi->radio->setCurrentText(qso.radioTx);
    txUi->potenza->setValue(qso.potenzaTx);
    txUi->trasmissione->setCurrentText(qso.trasmissioneTx);
    txUi->qsl->setCheckState(qso.qsl ? Qt::CheckState::Checked : Qt::CheckState::Unchecked);

    txUi->nominativiList->setRowCount(0);
    for (int i = 0; i < qso.nominativoTx.count(); i++) {
        int rowCount = txUi->nominativiList->rowCount();
        txUi->nominativiList->insertRow(rowCount);
        QTableWidgetItem *nomItem = new QTableWidgetItem(qso.nominativoTx[i].nominativo);
        QTableWidgetItem *opItem = new QTableWidgetItem(qso.nominativoTx[i].operatore);
        txUi->nominativiList->setItem(rowCount, 0, nomItem);
        txUi->nominativiList->setItem(rowCount, 1, opItem);
    }
}

void MainWindow::aggiornaQsoDaTxDialog(Qso &qso, Ui::Tx *txUi) {
    if (!txUi) {
        return;
    }

    qso.locatoreTx = txUi->locatore->text().trimmed().toUpper();
    qso.radioTx = txUi->radio->currentText().trimmed();
    qso.potenzaTx = txUi->potenza->value();
    qso.trasmissioneTx = txUi->trasmissione->currentText().trimmed();
    qso.qsl = txUi->qsl->checkState() == Qt::CheckState::Checked;

    qso.nominativoTx.clear();
    for (int row = 0; row < txUi->nominativiList->rowCount(); ++row) {
        QTableWidgetItem *nomItem = txUi->nominativiList->item(row, 0);
        QTableWidgetItem *opItem = txUi->nominativiList->item(row, 1);
        if (!nomItem) {
            continue;
        }
        Qso::NominativoNome nominativo;
        nominativo.nominativo = nomItem->text().trimmed().toUpper();
        nominativo.operatore = opItem ? opItem->text().trimmed().toUpper() : QString();
        if (!nominativo.nominativo.isEmpty()) {
            qso.nominativoTx.append(nominativo);
        }
    }
}

void MainWindow::aggiungiNominativoTx(Ui::Tx *txUi) {
    if (!txUi) {
        return;
    }

    QString nominativo = txUi->nominativo->currentText().trimmed().toUpper();
    QString operatore = txUi->operatore->text().trimmed().toUpper();

    if (!nominativo.isEmpty()) {
        bool duplicato = false;
        for (int row = 0; row < txUi->nominativiList->rowCount(); ++row) {
            QTableWidgetItem *item = txUi->nominativiList->item(row, 0);
            if (item && item->text() == nominativo) {
                duplicato = true;
                break;
            }
        }

        if (!duplicato) {
            int rowCount = txUi->nominativiList->rowCount();
            txUi->nominativiList->insertRow(rowCount);
            QTableWidgetItem *nomItem = new QTableWidgetItem(nominativo);
            QTableWidgetItem *opItem = new QTableWidgetItem(operatore);
            txUi->nominativiList->setItem(rowCount, 0, nomItem);
            txUi->nominativiList->setItem(rowCount, 1, opItem);

            aggiungiNominativoCombo(txUi->nominativo, nominativo);
            aggiungiNominativoCombo(tx->nominativo, nominativo);
        }
    }
}

void MainWindow::eliminaNominativoTx(Ui::Tx *txUi) {
    if (!txUi) {
        return;
    }

    int selectedRow = txUi->nominativiList->currentRow();
    if (selectedRow != -1) {
        txUi->nominativiList->removeRow(selectedRow);
    }
}

void MainWindow::setSelectedNominativoDBTx(const QString &txt, Ui::Tx *txUi) {
    if (!txUi) {
        return;
    }

    QSqlQuery *q = RFLog->getQueryBind();
    q->prepare("select operatore from qsoNominativi where nominativo = :nominativo and operatore is not null and operatore <> '' order by operatore limit 1");
    q->bindValue(":nominativo", txt);
    DBResult *res = RFLog->executeQuery(q);
    txUi->operatore->setText(res->getCella(0));
    delete q;
    delete res;
}

void MainWindow::modificaAltri(QVector<Qso::AltriParametri> &altro, QWidget *parent) {
    QDialog dialog(parent ? parent : this);
    dialog.setWindowTitle(tr("Altri parametri"));
    dialog.resize(520, 360);

    QVBoxLayout *layout = new QVBoxLayout(&dialog);

    QTableWidget *table = new QTableWidget(&dialog);
    table->setColumnCount(2);
    table->setHorizontalHeaderLabels(QStringList() << tr("Nome") << tr("Valore"));
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    layout->addWidget(table);

    for (const auto &item : altro) {
        int row = table->rowCount();
        table->insertRow(row);
        table->setItem(row, 0, new QTableWidgetItem(item.nome));
        table->setItem(row, 1, new QTableWidgetItem(item.valore));
    }

    QHBoxLayout *actionsLayout = new QHBoxLayout();
    QPushButton *aggiungi = new QPushButton(tr("Aggiungi"), &dialog);
    QPushButton *elimina = new QPushButton(tr("Elimina"), &dialog);
    actionsLayout->addWidget(aggiungi);
    actionsLayout->addWidget(elimina);
    actionsLayout->addStretch();
    layout->addLayout(actionsLayout);

    connect(aggiungi, &QPushButton::clicked, &dialog, [table]() {
        int row = table->rowCount();
        table->insertRow(row);
        table->setItem(row, 0, new QTableWidgetItem());
        table->setItem(row, 1, new QTableWidgetItem());
        table->setCurrentCell(row, 0);
    });

    connect(elimina, &QPushButton::clicked, &dialog, [table]() {
        int row = table->currentRow();
        if (row >= 0) {
            table->removeRow(row);
        }
    });

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Save)->setText(tr("Salva"));
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("Annulla"));
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    QVector<Qso::AltriParametri> nuovoAltro;
    for (int row = 0; row < table->rowCount(); ++row) {
        QTableWidgetItem *nomeItem = table->item(row, 0);
        QTableWidgetItem *valoreItem = table->item(row, 1);
        const QString nome = nomeItem ? nomeItem->text().trimmed() : QString();
        const QString valore = valoreItem ? valoreItem->text().trimmed() : QString();
        if (nome.isEmpty()) {
            continue;
        }
        Qso::AltriParametri parametro;
        parametro.nome = nome;
        parametro.valore = valore;
        nuovoAltro.append(parametro);
    }
    altro = nuovoAltro;
}

void MainWindow::aggiornaTabella()
{
    aggiornaEtichettaSuccessivo();
    ui->Tabella->setUpdatesEnabled(false);
    const bool wasSortingEnabled = ui->Tabella->isSortingEnabled();
    ui->Tabella->setSortingEnabled(false);

    // Svuota la tabella (sia contenuto sia intestazioni).
    ui->Tabella->clearContents();

    // Imposta il numero di righe e di colonne (se serve).
    // Se la tabella è già configurata, puoi evitare queste righe.
    ui->Tabella->setRowCount(qsoList.count());

    QStringList indiciRighe;
    indiciRighe.reserve(qsoList.count());
    for (int i = 0; i < qsoList.count(); ++i) {
        indiciRighe << QString::number(qsoList.count() - i);
    }
    ui->Tabella->setVerticalHeaderLabels(indiciRighe);


    for (int i = 0; i < qsoList.count(); i++) {
        aggiungiATabella(*qsoList[i], i);
    }

    ui->Tabella->resizeRowsToContents();
    ui->Tabella->resizeColumnsToContents();
    ui->Tabella->setSortingEnabled(wasSortingEnabled);

    ui->Tabella->setUpdatesEnabled(true);
    ui->Tabella->viewport()->update();
}

void MainWindow::aggiungiATabella(const Qso & qso, int row) {
        QString txt;
        QTableWidgetItem* item;
        QColor rosso(0xff, 0xdf, 0xdf);
        QColor verde(0xdf, 0xff, 0xdf);
        QColor verdescuro(0x0, 0x40, 0x0);
        QString freccia(QString(' ') + QChar(0x279C) + QString(' '));
        QFont font;



        int numNominativi = qso.nominativoTx.count();
        for (int j = 0; j < numNominativi; j++) {
            // Aggiungi sempre il nominativo
            txt += qso.nominativoTx[j].nominativo;

            // Se c'è l'operatore, appendi " -> operatore"
            if (!qso.nominativoTx[j].operatore.isEmpty()) {
                txt += freccia + qso.nominativoTx[j].operatore;
            }

            // Aggiungi il newline solo se NON siamo sull'ultimo elemento
            if (j < numNominativi - 1) {
                txt += "\n";
            }
        }

        // Crea l'item per la cella (riga = i, colonna = 1)
        item = new QTableWidgetItem(txt);

        item->setForeground(QBrush(verdescuro));

        item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);

        // sfondo
        if(qso.duplicato)
            item->setBackground(rosso);
        else
            item->setBackground(verde);

        // Font in grassetto
        font = item->font();
        font.setBold(true);
        item->setFont(font);

        // Inserisci l'item nella tabella
        ui->Tabella->setItem(row, 0, item);


        // RX LOCATORE
        item = new QTableWidgetItem(qso.locatoreRx);

        // Se duplicato == false, colore blu; altrimenti rosso
        if (!qso.duplicato) {
            item->setForeground(QBrush(Qt::blue));
        } else {
            item->setForeground(QBrush(Qt::red));
        }

        item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);

        // sfondo
        if(qso.duplicato)
            item->setBackground(rosso);
        else
            item->setBackground(verde);

        // Inserisci l'item nella tabella
        ui->Tabella->setItem(row, 1, item);


        // RX NOMINATIVO
        txt = qso.nominativoRx;
        if(!qso.operatoreRx.isEmpty())
            txt += freccia + qso.operatoreRx;

        item = new QTableWidgetItem(txt);

        // Se duplicato == false, colore blu; altrimenti rosso
        if (!qso.duplicato)
            item->setForeground(QBrush(Qt::blue));
        else
            item->setForeground(QBrush(Qt::red));

        item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);

        // sfondo
        if(qso.duplicato)
            item->setBackground(rosso);
        else
            item->setBackground(verde);

        // Font in grassetto
        font = item->font();
        font.setBold(true);
        item->setFont(font);

        // Inserisci l'item nella tabella
        ui->Tabella->setItem(row, 2, item);


        // FREQ. RX
        item = new QTableWidgetItem(QString::number(qso.frequenzaRx) + " MHz");

        item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);

        // sfondo
        if(qso.duplicato)
            item->setBackground(rosso);
        else
            item->setBackground(verde);

        // Inserisci l'item nella tabella
        ui->Tabella->setItem(row, 3, item);

        // BANDA
        item = new QTableWidgetItem(QString::number(qso.getBandaMt()) + " mt");

        item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);

        // sfondo
        if(qso.duplicato)
            item->setBackground(rosso);
        else
            item->setBackground(verde);

        // Inserisci l'item nella tabella
        ui->Tabella->setItem(row, 4, item);

        // SEGNALE
        item = new QTableWidgetItem(QString::number(qso.segnaleRx));

        item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);

        // sfondo
        if(qso.duplicato)
            item->setBackground(rosso);
        else
            item->setBackground(verde);

        // Inserisci l'item nella tabella
        ui->Tabella->setItem(row, 5, item);

        // TX
        item = new QTableWidgetItem(qso.trasmissioneTx);

        item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);

        // sfondo
        if(qso.duplicato)
            item->setBackground(rosso);
        else
            item->setBackground(verde);

        // Inserisci l'item nella tabella
        ui->Tabella->setItem(row, 6, item);

        // PROG. RX
        item = new QTableWidgetItem(qso.progressivoRx.trimmed());

        item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);

        // sfondo
        if(qso.duplicato)
            item->setBackground(rosso);
        else
            item->setBackground(verde);

        // Inserisci l'item nella tabella
        ui->Tabella->setItem(row, 7, item);


        // ORA
        QLocale locale = QLocale::system();
        txt = locale.toString(qso.orarioRx, QLocale::ShortFormat);
        item = new QTableWidgetItem(txt);

        item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);

        // sfondo
        if(qso.duplicato)
            item->setBackground(rosso);
        else
            item->setBackground(verde);

        // Inserisci l'item nella tabella
        ui->Tabella->setItem(row, 8, item);


        // INFO
        item = new QTableWidgetItem(QString::number(Coordinate::distanzaKm(qso.locatoreTx, qso.locatoreRx), 'f', 2) + " Km");

        item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);

        // sfondo
        if(qso.duplicato)
            item->setBackground(rosso);
        else
            item->setBackground(verde);

        // Inserisci l'item nella tabella
        ui->Tabella->setItem(row, 9, item);
}


void MainWindow::setMatriceConAspect(const QString &locatoreDa, const QString &locatoreA) {
    // Le proporzioni (e il loro aggiornamento quando la finestra cambia dimensione) le gestisce la mappa.
    mappa->setMatrice(locatoreDa, locatoreA);
}

void MainWindow::aggiungiNominativoCombo(QComboBox *combo, const QString &nominativo) {
    if (!combo) {
        return;
    }

    const QString upper = nominativo.trimmed().toUpper();
    if (upper.isEmpty()) {
        return;
    }

    for (int i = 0; i < combo->count(); ++i) {
        if (combo->itemText(i).trimmed().toUpper() == upper) {
            return;
        }
    }

    combo->addItem(upper);
}

void MainWindow::configuraPreferitiTable(QTableWidget *table) {
    if (!table) {
        return;
    }

    table->setColumnCount(2);
    table->verticalHeader()->setDefaultSectionSize(10);
    QFont font = table->font();
    font.setPointSize(8);
    table->setFont(font);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event) {
    if (watched == ui->Tabella && event->type() == QEvent::KeyPress) {
        QKeyEvent *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            const QModelIndex current = ui->Tabella->currentIndex();
            if (current.isValid()) {
                modificaTxDaTabella(current);
                return true;
            }
        }
        if (keyEvent->key() == Qt::Key_Delete) {
            eliminaQsoSelezionato();
            return true;
        }
        if (keyEvent->matches(QKeySequence::Undo)) {
            annullaUltimoQso();
            return true;
        }
    }

    const bool campoInput = watched == Nominativo || watched == Locatore || watched == Progressivo
                            || watched == Segnale || watched == Frequenza || watched == Orario;
    if (campoInput && event->type() == QEvent::KeyPress) {
        QKeyEvent *keyEvent = static_cast<QKeyEvent *>(event);
        QWidget *campo = static_cast<QWidget *>(watched);

        // Spazio = campo successivo (nominativi e locatori non hanno spazi; l'orario sì).
        if (keyEvent->key() == Qt::Key_Space && keyEvent->modifiers() == Qt::NoModifier && watched != Orario) {
            QKeyEvent tab(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
            QCoreApplication::sendEvent(campo, &tab);
            return true;
        }

        // F2..F10: frequenze più usate (F11 resta per lo schermo intero)
        if (keyEvent->key() >= Qt::Key_F2 && keyEvent->key() <= Qt::Key_F10 && keyEvent->modifiers() == Qt::NoModifier) {
            impostaFrequenzaRapida(keyEvent->key() - Qt::Key_F2);
            return true;
        }

        // Ctrl+Z con il nominativo vuoto: annulla l'ultimo QSO (con testo, resta l'annulla del campo).
        if (watched == Nominativo && keyEvent->matches(QKeySequence::Undo) && Nominativo->text().isEmpty()) {
            annullaUltimoQso();
            return true;
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::eliminaQsoSelezionato() {
    const int row = ui->Tabella->currentRow();
    if (row < 0 || row >= qsoList.count() || !qsoList[row]) {
        return;
    }
    eliminaQso(row, tr("Sei sicuro di voler cancellare la riga selezionata?"), QMessageBox::No);
}

void MainWindow::annullaUltimoQso() {
    if (qsoList.isEmpty() || !qsoList.first()) {
        statusBar()->showMessage(tr("Nessun QSO da annullare"), 4000);
        return;
    }
    // Il QSO più recente è il primo della lista. Invio conferma subito.
    eliminaQso(0, tr("Annullare l'ultimo QSO con %1?").arg(qsoList.first()->nominativoRx), QMessageBox::Yes);
}

void MainWindow::eliminaQso(int row, const QString &domanda, QMessageBox::StandardButton predefinito) {
    Qso *qso = qsoList[row];

    const QMessageBox::StandardButton confirm = QMessageBox::question(
        this,
        tr("Conferma eliminazione"),
        domanda,
        QMessageBox::Yes | QMessageBox::No,
        predefinito
        );

    if (confirm != QMessageBox::Yes) {
        return;
    }

    const QString nominativo = qso->nominativoRx;
    qso->eliminaDB();
    qsoList.removeAt(row);
    delete qso;

    ricalcolaDuplicatiQso();
    aggiornaEtichettaSuccessivo();
    aggiornaTabella();
    updateMappaLocatori();
    statusBar()->showMessage(tr("QSO con %1 eliminato").arg(nominativo), 5000);
    Nominativo->setFocus();
}

void MainWindow::inserisciInTabella(const Qso &qso) {
    QTableWidget *tabella = ui->Tabella;
    const bool ordinamento = tabella->isSortingEnabled();
    tabella->setSortingEnabled(false);

    tabella->insertRow(0);
    aggiungiATabella(qso, 0);
    tabella->setVerticalHeaderItem(0, new QTableWidgetItem(QString::number(qsoList.count())));
    tabella->resizeRowToContents(0);

    // Allarga una colonna solo se il testo nuovo non ci sta (resizeColumnsToContents rilegge tutte le righe).
    QHeaderView *intestazione = tabella->horizontalHeader();
    for (int c = 0; c < tabella->columnCount(); c++) {
        const QTableWidgetItem *item = tabella->item(0, c);
        if (!item)
            continue;
        const QFontMetrics fm(item->font());
        int larghezza = 0;
        for (const QString &riga : item->text().split('\n'))
            larghezza = qMax(larghezza, fm.horizontalAdvance(riga));
        larghezza += 2 * tabella->style()->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, tabella) + 12;
        if (larghezza > intestazione->sectionSize(c))
            intestazione->resizeSection(c, larghezza);
    }

    tabella->setSortingEnabled(ordinamento);
}

void MainWindow::aggiungiLineaMappa(const Qso &qso) {
    const Linee linea = qso.getLinea();
    if (!Coordinate::validaLocatore(linea.locatore_da) || !Coordinate::validaLocatore(linea.locatore_a))
        return;

    const Mappa::tipoMappa tipo = mappa->getTipo();
    const bool confini = tipo == Mappa::tipoMappa::stati || tipo == Mappa::tipoMappa::regioni
                         || tipo == Mappa::tipoMappa::provincie || tipo == Mappa::tipoMappa::comuni;

    if (mappa->contiene(linea.locatore_da) && mappa->contiene(linea.locatore_a)) {
        // La linea sta nella vista attuale: basta aggiungerla.
        mappa->addLinea(linea, !confini);
        if (confini)
            mappa->reload(); // serve per evidenziare il gruppo della destinazione
    } else {
        updateMappaLocatori();
    }
}

void MainWindow::aggiornaInfoInput() {
    if (!infoInput)
        return;

    static const char *const punti[16] = {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
                                          "S", "SSO", "SO", "OSO", "O", "ONO", "NO", "NNO"};
    QStringList parti;
    const QString nominativo = Nominativo->text().trimmed().toUpper();
    const QString modo = tx->trasmissione->currentText().trimmed();
    const double frequenza = frequenzaCorrente();

    if (nominativo.length() >= 3) {
        if (frequenza > 0 && duplicatoInLista(Qso::chiaveDuplicato(nominativo, frequenza, modo))) {
            parti << tr("DUPLICATO su %1 m %2").arg(QString::number(Qso::bandaMt(frequenza)), modo);
        }

        int quanti = 0;
        const Qso *ultimo = nullptr;
        for (const Qso *q : qsoList) {
            if (q && q->nominativoRx.trimmed().toUpper() == nominativo) {
                quanti++;
                if (!ultimo)
                    ultimo = q;
            }
        }
        if (ultimo) {
            QString t = tr("%1 QSO in questo log, ultimo %2 su %3 m %4")
                            .arg(quanti)
                            .arg(QLocale::system().toString(ultimo->orarioRx.toLocalTime(), QLocale::ShortFormat),
                                 QString::number(ultimo->getBandaMt()), ultimo->trasmissioneTx);
            if (!ultimo->locatoreRx.isEmpty())
                t += QStringLiteral(" (%1)").arg(ultimo->locatoreRx);
            parti << t;
        }

        if (numeroLog > 0) {
            std::unique_ptr<QSqlQuery> q(RFLog->getQueryBind());
            q->setForwardOnly(true);
            q->prepare("SELECT count(*) FROM qso WHERE nominativoRx = ? AND idLog <> ?");
            q->bindValue(0, nominativo);
            q->bindValue(1, numeroLog);
            if (q->exec() && q->next() && q->value(0).toInt() > 0)
                parti << tr("%1 QSO in altri log").arg(q->value(0).toInt());
        }
    }

    const QString loc = Locatore->text().trimmed().toUpper();
    const QString mio = tx->locatore->text().trimmed().toUpper();
    const bool locValido = Coordinate::validaLocatore(loc);
    if (locValido && Coordinate::validaLocatore(mio)) {
        const double az = Coordinate::azimutGradi(mio, loc);
        parti << tr("%1 km, azimut %2° %3")
                     .arg(QString::number(Coordinate::distanzaKm(mio, loc), 'f', 0))
                     .arg(qRound(az) % 360)
                     .arg(QLatin1String(punti[int(std::floor(az / 22.5 + 0.5)) % 16]));
    } else if (loc.length() >= 6 && !locValido) {
        parti << tr("locatore non valido (formato AA00AA)");
    }

    // Locatore in rosso quando è completo ma sbagliato.
    QPalette pal = Locatore->palette();
    pal.setColor(QPalette::Text, (loc.length() >= 6 && !locValido) ? Qt::red : nominativoDefaultPalette.color(QPalette::Text));
    Locatore->setPalette(pal);

    infoInput->setText(parti.join(QStringLiteral("   ·   ")));
}

void MainWindow::impostaFrequenzaRapida(int indice) {
    const QStringList lista = frequenzaSuggerimentiPrincipali();
    if (indice < 0 || indice >= lista.size())
        return;

    const QString voce = lista.at(indice);
    Frequenza->setText(QString::number(parseFrequencyValue(voce), 'f', 3));

    // Se la voce indica un modo che esiste nel pannello TX (es. "(20m SSB)"), lo seleziona.
    static const QRegularExpression modoRe(QStringLiteral(R"(\(\S+\s+([A-Za-z0-9]+)\))"));
    const QRegularExpressionMatch m = modoRe.match(voce);
    if (m.hasMatch()) {
        const int i = tx->trasmissione->findText(m.captured(1), Qt::MatchFixedString);
        if (i >= 0)
            tx->trasmissione->setCurrentIndex(i);
    }
    statusBar()->showMessage(tr("Frequenza: %1").arg(voce), 4000);
}

