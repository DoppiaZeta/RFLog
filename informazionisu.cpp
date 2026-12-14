#include <QApplication>
#include <QDialogButtonBox>
#include <QFile>
#include <QHBoxLayout>
#include <QPushButton>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QPixmap>

#include "informazionisu.h"

InformazioniSu::InformazioniSu(QWidget *parent)
    : QDialog(parent) {
    QVBoxLayout *layout = new QVBoxLayout(this);
    setWindowTitle(tr("Informazioni su RFLog"));

    QHBoxLayout *headerLayout = new QHBoxLayout();
    QLabel *img = new QLabel(this);
    QPixmap pix(":/antenna_log_trasparente.png");
    img->setPixmap(pix);
    img->setScaledContents(true);
    img->setFixedSize(72, 72);

    const QString dettagliVersioni = tr("Compilatore: %1\nQt: %2")
                                         .arg(versioneCompilatore(), QString::fromLatin1(qVersion()));

    QLabel *creatoDa = new QLabel(
        tr("RFLog\n"
           "Creato da Tommaso Moro\n"
           "IN3KGW DoppiaZeta KaksiTzeta\n"
           "Anno: 2025 e successivi\n"
           "%1")
            .arg(dettagliVersioni),
        this);
    creatoDa->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    headerLayout->addWidget(img);
    headerLayout->addStretch();
    headerLayout->addWidget(creatoDa);

    QTabWidget *tabs = new QTabWidget(this);
    auto loadFile = [](const QString &path, const QString &fallbackLabel) {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            return QString::fromUtf8(file.readAll());
        }
        return QObject::tr("%1\n\nImpossibile leggere il file: %2").arg(fallbackLabel, path);
    };

    // le licenze sono nelle risorse del programma: si leggono da qualunque cartella lo si avvii
    QPlainTextEdit *licenseRfLog = new QPlainTextEdit(this);
    licenseRfLog->setReadOnly(true);
    licenseRfLog->setPlainText(loadFile(QStringLiteral(":/LICENSE.txt"), tr("Licenza RFLog")));

    QPlainTextEdit *licenseLocatori = new QPlainTextEdit(this);
    licenseLocatori->setReadOnly(true);
    licenseLocatori->setPlainText(loadFile(QStringLiteral(":/LICENSE_locatoriDB.txt"), tr("Licenza Locatori DB")));

    QPlainTextEdit *licenzaQt = new QPlainTextEdit(this);
    licenzaQt->setReadOnly(true);
    const QString versioneQt = QString::fromLatin1(qVersion());
    licenzaQt->setPlainText(
        tr("RFLog usa le librerie Qt %1 (The Qt Company Ltd. e altri), con licenza GNU LGPL versione 3.\n\n"
           "Le librerie Qt sono file separati dal programma: puoi sostituirle con una tua versione modificata "
           "compatibile. Nei pacchetti per Windows, macOS e AppImage trovi i testi delle licenze e l'elenco "
           "delle parti di terzi nella cartella LICENZE.\n\n"
           "Codice sorgente di Qt %1:\n%2\n\n"
           "Licenza LGPL v3: https://www.gnu.org/licenses/lgpl-3.0.html")
            .arg(versioneQt,
                 QStringLiteral("https://download.qt.io/archive/qt/%1/%2/submodules/")
                     .arg(versioneQt.section(QLatin1Char('.'), 0, 1), versioneQt)));

    tabs->addTab(licenseRfLog, tr("Licenza RFLog"));
    tabs->addTab(licenseLocatori, tr("Licenza Locatori DB"));
    tabs->addTab(licenzaQt, QStringLiteral("Qt"));

    QDialogButtonBox *pulsanti = new QDialogButtonBox(QDialogButtonBox::Close, this);
    QPushButton *informazioniQt = pulsanti->addButton(tr("Informazioni su Qt"), QDialogButtonBox::ActionRole);
    connect(informazioniQt, &QPushButton::clicked, this, [this]() { QMessageBox::aboutQt(this); });
    connect(pulsanti, &QDialogButtonBox::rejected, this, &QDialog::reject);

    layout->addLayout(headerLayout);
    layout->addWidget(tabs);
    layout->addWidget(pulsanti);

    resize(640, 480);
}

QString InformazioniSu::versioneCompilatore() const {
#if defined(__clang__)
    return QStringLiteral("Clang %1.%2.%3")
        .arg(__clang_major__)
        .arg(__clang_minor__)
        .arg(__clang_patchlevel__);
#elif defined(__GNUC__)
    return QStringLiteral("GCC %1.%2.%3")
        .arg(__GNUC__)
        .arg(__GNUC_MINOR__)
        .arg(__GNUC_PATCHLEVEL__);
#elif defined(_MSC_VER)
    return QStringLiteral("MSVC %1").arg(_MSC_VER);
#else
    return tr("Sconosciuto");
#endif
}
