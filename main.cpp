#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

#include "mainwindow.h"

#ifdef Q_OS_MACOS
// Su macOS un'app aperta dal Finder parte dalla cartella "/": i database e il log stanno in
// ~/Library/Application Support/RFLog, copiati la prima volta da RFLog.app/Contents/Resources.
static void preparaCartellaDati()
{
    const QString dati = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const QString risorse = QCoreApplication::applicationDirPath() + QStringLiteral("/../Resources/");
    QDir().mkpath(dati);
    for (const QString &nome : {QStringLiteral("locatori.db"), QStringLiteral("nominativi.db")}) {
        const QFileInfo origine(risorse + nome);
        const QFileInfo copia(dati + QLatin1Char('/') + nome);
        if (!origine.exists())
            continue;
        // locatori.db solo la prima volta (RFLog ci salva colori e modifiche),
        // nominativi.db anche quando l'app porta una versione più recente
        const bool aggiorna = !copia.exists()
                              || (nome == QStringLiteral("nominativi.db") && origine.lastModified() > copia.lastModified());
        if (aggiorna) {
            QFile::remove(copia.filePath());
            QFile::copy(origine.filePath(), copia.filePath());
            QFile(copia.filePath()).setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup | QFile::ReadOther);
        }
    }
    QDir::setCurrent(dati);
}
#endif

int main(int argc, char *argv[])
{
    QApplication a(argc, argv);

    a.setWindowIcon(QIcon(":/antenna_log_trasparente.png"));

    a.setApplicationName("RFLog");
    a.setOrganizationName("");
    a.setOrganizationDomain("");

#ifdef Q_OS_MACOS
    preparaCartellaDati();
#endif

    MainWindow w;
    w.show();
    return a.exec();
}
